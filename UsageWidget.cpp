// UsageWidget - 额度监控桌面小部件 (Codex / Antigravity / Meta Muse)
// 原生 Win32 + GDI，单文件，静态 CRT。
// 数据源：
//   Codex       : 读取 %USERPROFILE%\.codex\sessions\YYYY\MM\DD\*.jsonl 末尾的 rate_limits（纯本地，零网络）
//   Antigravity : 官方命令 `agy usage --json`
//   Meta Muse   : `muse usage --json`（可在 ini 中修改）
// 构建: build.bat

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <imm.h>
#include <winhttp.h>
#include <wincodec.h>
#include <commdlg.h>
#include <objbase.h>
#include <string>
#include <vector>
#include <memory>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "imm32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")

static bool g_en = false;
static const wchar_t* Tr(const wchar_t* zh, const wchar_t* en) { return g_en ? en : zh; }
static const std::wstring& Pick(const std::wstring& zh, const std::wstring& en) { return (g_en && !en.empty()) ? en : zh; }

// ============================================================ 迷你 JSON 解析
struct JVal {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    double n = 0; bool b = false; std::string s;
    std::vector<JVal> a;
    std::vector<std::pair<std::string, JVal>> o;
    const JVal* get(const char* k) const {
        if (t != Obj) return nullptr;
        for (auto& kv : o) if (kv.first == k) return &kv.second;
        return nullptr;
    }
};

struct JParser {
    const char* p; const char* e; int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    static void utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    bool hex4(unsigned& v) {
        if (e - p < 4) return false; v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = *p++; v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool str(std::string& out) {
        ++p;
        while (p < e) {
            char c = *p++;
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (p >= e) return false;
            char x = *p++;
            switch (x) {
            case 'n': out += '\n'; break; case 't': out += '\t'; break;
            case 'r': out += '\r'; break; case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                unsigned cp; if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2; unsigned lo; if (!hex4(lo)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(out, cp); break;
            }
            default: out += x;
            }
        }
        return false;
    }
    bool parse(JVal& v) {
        ws(); if (p >= e || ++depth > 64) return false;
        bool ok = false; char c = *p;
        if (c == '{') {
            ++p; v.t = JVal::Obj; ws();
            if (p < e && *p == '}') { ++p; ok = true; }
            else for (;;) {
                ws(); if (p >= e || *p != '"') break;
                std::string k; if (!str(k)) break;
                ws(); if (p >= e || *p != ':') break; ++p;
                JVal val; if (!parse(val)) break;
                v.o.emplace_back(std::move(k), std::move(val));
                ws(); if (p >= e) break;
                if (*p == ',') { ++p; continue; }
                if (*p == '}') { ++p; ok = true; }
                break;
            }
        } else if (c == '[') {
            ++p; v.t = JVal::Arr; ws();
            if (p < e && *p == ']') { ++p; ok = true; }
            else for (;;) {
                JVal val; if (!parse(val)) break;
                v.a.push_back(std::move(val));
                ws(); if (p >= e) break;
                if (*p == ',') { ++p; continue; }
                if (*p == ']') { ++p; ok = true; }
                break;
            }
        } else if (c == '"') { v.t = JVal::Str; ok = str(v.s); }
        else if (e - p >= 4 && !strncmp(p, "true", 4)) { v.t = JVal::Bool; v.b = true; p += 4; ok = true; }
        else if (e - p >= 5 && !strncmp(p, "false", 5)) { v.t = JVal::Bool; p += 5; ok = true; }
        else if (e - p >= 4 && !strncmp(p, "null", 4)) { p += 4; ok = true; }
        else if (c == '-' || (c >= '0' && c <= '9')) {
            char* end; v.n = strtod(p, &end); v.t = JVal::Num;
            ok = end > p && end <= e; p = end;
        }
        --depth; return ok;
    }
};

// ============================================================ 工具函数
static std::wstring ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) { cp = CP_ACP; n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0); }
    std::wstring w(n, L'\0');
    MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static std::string JsonEscape(const std::string& s) {
    std::string o; o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\b': o += "\\b"; break;
        case '\f': o += "\\f"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
            else o += (char)c;
        }
    }
    return o;
}

static std::string FormatIsoUtc(time_t t) {
    if (t <= 0) return "";
    struct tm gm = {};
    if (gmtime_s(&gm, &t) != 0) return "";
    char b[32];
    snprintf(b, sizeof(b), "%04d-%02d-%02dT%02d:%02d:%02dZ",
        gm.tm_year + 1900, gm.tm_mon + 1, gm.tm_mday, gm.tm_hour, gm.tm_min, gm.tm_sec);
    return b;
}

static std::string NormKey(const std::string& k) {
    std::string r;
    for (char c : k) { if (c == '_' || c == '-' || c == ' ') continue; r += (char)tolower((unsigned char)c); }
    return r;
}
static bool In(const std::string& k, std::initializer_list<const char*> l) {
    for (auto x : l) if (k == x) return true;
    return false;
}
static bool NumOf(const JVal& v, double& out, bool* hadPct = nullptr) {
    if (v.t == JVal::Num) { out = v.n; return true; }
    if (v.t == JVal::Str && !v.s.empty()) {
        char* end; double d = strtod(v.s.c_str(), &end);
        if (end == v.s.c_str()) return false;
        while (*end == ' ') ++end;
        if (*end == '%') { if (hadPct) *hadPct = true; ++end; }
        if (*end) return false;
        out = d; return true;
    }
    return false;
}
static time_t ParseIso(std::string s) {
    for (auto& c : s) if (c == ' ') c = 'T';
    int Y, M, D, h = 0, m = 0; double sec = 0;
    int got = sscanf_s(s.c_str(), "%d-%d-%dT%d:%d:%lf", &Y, &M, &D, &h, &m, &sec);
    if (got < 3) return 0;
    struct tm t = {}; t.tm_year = Y - 1900; t.tm_mon = M - 1; t.tm_mday = D;
    t.tm_hour = h; t.tm_min = m; t.tm_sec = (int)sec;
    size_t tz = s.size() > 10 ? s.find_first_of("Z+-", 11) : std::string::npos;
    if (tz == std::string::npos) { t.tm_isdst = -1; return mktime(&t); }
    time_t r = _mkgmtime(&t);
    if (s[tz] != 'Z') {
        int oh = 0, om = 0;
        sscanf_s(s.c_str() + tz + 1, "%d:%d", &oh, &om);
        if (oh >= 100) { om = oh % 100; oh /= 100; }
        long off = oh * 3600 + om * 60;
        r -= (s[tz] == '+') ? off : -off;
    }
    return r;
}
static time_t TimeOf(const JVal& v) {
    double d;
    if (NumOf(v, d)) { if (d > 1e12) d /= 1000; return d > 1e8 ? (time_t)d : 0; }
    if (v.t == JVal::Str) return ParseIso(v.s);
    return 0;
}
static std::wstring WindowLabelZh(double minutes) {
    wchar_t b[32];
    int mi = (int)std::lround(minutes);
    if (mi == 10080) return L"每周";
    if (mi == 1440) return L"每日";
    if (mi % 1440 == 0) { swprintf_s(b, L"%d天", mi / 1440); return b; }
    if (mi % 60 == 0) { swprintf_s(b, L"%d小时", mi / 60); return b; }
    swprintf_s(b, L"%d分钟", mi); return b;
}
static std::wstring WindowLabelEn(double minutes) {
    wchar_t b[32];
    int mi = (int)std::lround(minutes);
    if (mi == 10080) return L"Weekly";
    if (mi == 1440) return L"Daily";
    if (mi % 1440 == 0) { swprintf_s(b, L"%dd", mi / 1440); return b; }
    if (mi % 60 == 0) { swprintf_s(b, L"%dh", mi / 60); return b; }
    swprintf_s(b, L"%dm", mi); return b;
}
static std::wstring WindowLabelStrZh(const std::string& s) {
    std::string k = NormKey(s);
    if (In(k, { "weekly", "week", "7d", "1w", "secondary" })) return L"每周";
    if (In(k, { "daily", "day", "1d", "24h" })) return L"每日";
    if (In(k, { "5h", "5hour", "5hours", "fivehour", "fivehours", "hourly5", "primary", "session" })) return L"5小时";
    return ToWide(s);
}
static std::wstring WindowLabelStrEn(const std::string& s) {
    std::string k = NormKey(s);
    if (In(k, { "weekly", "week", "7d", "1w", "secondary" })) return L"Weekly";
    if (In(k, { "daily", "day", "1d", "24h" })) return L"Daily";
    if (In(k, { "5h", "5hour", "5hours", "fivehour", "fivehours", "hourly5", "primary", "session" })) return L"5h";
    return ToWide(s);
}

// ============================================================ 额度提取（通用启发式）
struct Item {
    std::wstring label, labelEn;
    std::wstring valueText;   // 非空时替代百分比文本显示（如金额 "¥110.00"）
    std::wstring subText, subTextEn; // 非空时替代重置倒计时显示（如 "赠 ¥10.00"）
    double remain = -1;
    time_t reset = 0;
    bool showBar = true;
    // 用于中转站统一格式上传的结构化字段（不含敏感信息）
    bool isBalance = false, avail = true;
    std::string currency;
    double balance = NAN, grantedBal = NAN, toppedBal = NAN;
    double remainingTokens = NAN, totalTokens = NAN;
};

static void Extract(const JVal& v, const std::string& ctx, const std::string& parentKey, std::vector<Item>& out) {
    if (v.t == JVal::Arr) { for (auto& x : v.a) Extract(x, ctx, parentKey, out); return; }
    if (v.t != JVal::Obj) return;
    std::string name, winStr;
    double rp = NAN, remAbs = NAN, usedAbs = NAN, limAbs = NAN, resetIn = -1, winMin = -1;
    time_t reset = 0;
    for (auto& kv : v.o) {
        std::string k = NormKey(kv.first);
        const JVal& x = kv.second;
        double d; bool pct = false;
        if (x.t == JVal::Str && name.empty() &&
            In(k, { "name", "label", "displayname", "title", "model", "modelgroup", "modelgroupname", "group", "groupname", "limitname", "quotaname" })) { name = x.s; continue; }
        if (x.t == JVal::Str && In(k, { "window", "period", "interval", "windowtype", "limittype", "type", "kind", "duration", "windowname" })) { winStr = x.s; continue; }
        if (In(k, { "remainingpercent", "remainingpercentage", "percentremaining", "percentleft", "leftpercent", "remainingpct", "remainpercent" }) && NumOf(x, d)) rp = d;
        else if (In(k, { "remainingfraction", "fractionremaining", "remainingratio", "remainfraction" }) && NumOf(x, d)) rp = d * 100;
        else if (In(k, { "usedpercent", "usagepercent", "percentused", "usedpercentage", "usagepercentage", "usedpct" }) && NumOf(x, d)) rp = 100 - d;
        else if (In(k, { "usedfraction", "usagefraction", "usedratio" }) && NumOf(x, d)) rp = 100 - d * 100;
        else if (In(k, { "remaining", "left", "remainingcount", "remainingrequests", "remainingquota", "remain" }) && NumOf(x, d, &pct)) { if (pct) rp = d; else remAbs = d; }
        else if (In(k, { "used", "usage", "usedcount", "consumed" }) && NumOf(x, d, &pct)) { if (pct) rp = 100 - d; else usedAbs = d; }
        else if (In(k, { "limit", "total", "max", "quota", "capacity", "allowance" }) && NumOf(x, d)) limAbs = d;
        else if (In(k, { "resetsat", "resetat", "resettime", "resetstime", "resettimestamp", "nextreset", "resetdate", "nextresettime", "resetsattime" })) reset = TimeOf(x);
        else if (In(k, { "resetsinseconds", "resetinseconds", "secondsuntilreset", "resetsin", "resetseconds", "secondstoreset" }) && NumOf(x, d)) resetIn = d;
        else if (In(k, { "windowminutes", "windowmins" }) && NumOf(x, d)) winMin = d;
        else if (In(k, { "windowseconds", "windowsecs" }) && NumOf(x, d)) winMin = d / 60;
        else if (In(k, { "windowhours" }) && NumOf(x, d)) winMin = d * 60;
        else if (In(k, { "windowdays" }) && NumOf(x, d)) winMin = d * 1440;
    }
    if (std::isnan(rp) && limAbs > 0) {
        if (!std::isnan(remAbs)) rp = remAbs / limAbs * 100;
        else if (!std::isnan(usedAbs)) rp = 100 - usedAbs / limAbs * 100;
    }
    if (!std::isnan(rp)) {
        Item it;
        std::wstring winZh = winMin > 0 ? WindowLabelZh(winMin) : (!winStr.empty() ? WindowLabelStrZh(winStr) : L"");
        std::wstring winEn = winMin > 0 ? WindowLabelEn(winMin) : (!winStr.empty() ? WindowLabelStrEn(winStr) : L"");
        std::vector<std::wstring> pZh, pEn;
        if (!ctx.empty() && ctx != name) { auto w = ToWide(ctx); pZh.push_back(w); pEn.push_back(w); }
        if (!name.empty()) { auto w = ToWide(name); pZh.push_back(w); pEn.push_back(w); }
        if (!winZh.empty()) { pZh.push_back(winZh); pEn.push_back(winEn); }
        if (pZh.empty() && !parentKey.empty()) { pZh.push_back(WindowLabelStrZh(parentKey)); pEn.push_back(WindowLabelStrEn(parentKey)); }
        for (size_t i = 0; i < pZh.size(); ++i) {
            if (i) { it.label += L" · "; it.labelEn += L" · "; }
            it.label += pZh[i]; it.labelEn += pEn[i];
        }
        if (it.label.empty()) { it.label = L"额度"; it.labelEn = L"Quota"; }
        it.remain = std::min(100.0, std::max(0.0, rp));
        it.reset = reset ? reset : (resetIn >= 0 ? time(nullptr) + (time_t)resetIn : 0);
        out.push_back(it);
    }
    std::string childCtx = name.empty() ? ctx : name;
    for (auto& kv : v.o)
        if (kv.second.t == JVal::Obj || kv.second.t == JVal::Arr) Extract(kv.second, childCtx, kv.first, out);
}

// ============================================================ 数据获取
struct Result {
    std::vector<Item> items;
    std::wstring status, statusEn, extra, extraEn;
    bool ok = false, unchanged = false;
    time_t dataTime = 0;
    std::wstring codexPath; FILETIME codexMt = {};
};

struct FileInfo { std::wstring path; FILETIME mt; };

static std::vector<std::wstring> ListNames(const std::wstring& dir, bool wantDirs, const wchar_t* pat) {
    std::vector<std::wstring> r;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"\\" + pat).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return r;
    do {
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isDir != wantDirs || fd.cFileName[0] == L'.') continue;
        r.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(r.begin(), r.end(), std::greater<std::wstring>());
    return r;
}

static std::vector<FileInfo> CodexCandidates(const std::wstring& base, size_t want) {
    std::vector<FileInfo> out;
    for (auto& y : ListNames(base, true, L"*")) {
        for (auto& m : ListNames(base + L"\\" + y, true, L"*")) {
            for (auto& d : ListNames(base + L"\\" + y + L"\\" + m, true, L"*")) {
                std::wstring dir = base + L"\\" + y + L"\\" + m + L"\\" + d;
                std::vector<FileInfo> day;
                WIN32_FIND_DATAW fd;
                HANDLE h = FindFirstFileExW((dir + L"\\*.jsonl").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
                if (h != INVALID_HANDLE_VALUE) {
                    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) day.push_back({ dir + L"\\" + fd.cFileName, fd.ftLastWriteTime }); }
                    while (FindNextFileW(h, &fd));
                    FindClose(h);
                }
                std::sort(day.begin(), day.end(), [](const FileInfo& a, const FileInfo& b) { return CompareFileTime(&a.mt, &b.mt) > 0; });
                for (auto& f : day) out.push_back(f);
                if (out.size() >= want) return out;
            }
        }
    }
    return out;
}

static bool ReadFileRange(const std::wstring& path, size_t maxTail, std::string& buf, bool& whole) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz; GetFileSizeEx(h, &sz);
    size_t n = (size_t)std::min<long long>(sz.QuadPart, (long long)maxTail);
    whole = (long long)n == sz.QuadPart;
    LARGE_INTEGER off; off.QuadPart = sz.QuadPart - n;
    SetFilePointerEx(h, off, nullptr, FILE_BEGIN);
    buf.resize(n);
    DWORD got = 0; size_t done = 0;
    while (done < n && ReadFile(h, &buf[done], (DWORD)std::min<size_t>(n - done, 1 << 20), &got, nullptr) && got) done += got;
    buf.resize(done);
    CloseHandle(h);
    return true;
}

static bool FindRateLimits(const std::string& buf, Result& r) {
    const std::string key = "\"rate_limits\":{";
    size_t pos = std::string::npos;
    while ((pos = buf.rfind(key, pos)) != std::string::npos) {
        size_t ls = buf.rfind('\n', pos); ls = (ls == std::string::npos) ? 0 : ls + 1;
        size_t le = buf.find('\n', pos); if (le == std::string::npos) le = buf.size();
        JVal root; JParser P{ buf.data() + ls, buf.data() + le };
        if (P.parse(root)) {
            const JVal* pl = root.get("payload");
            const JVal* rl = pl ? pl->get("rate_limits") : nullptr;
            if (rl && rl->t == JVal::Obj) {
                std::vector<Item> items;
                Extract(*rl, "", "", items);
                if (!items.empty()) {
                    r.items = std::move(items);
                    if (auto ts = root.get("timestamp")) r.dataTime = TimeOf(*ts);
                    if (auto pt = rl->get("plan_type")) if (pt->t == JVal::Str) r.extra = ToWide(pt->s);
                    return true;
                }
            }
        }
        if (pos == 0) break;
        --pos;
    }
    return false;
}

static bool LoadCodexAuth(std::wstring& token, std::wstring& accountId) {
    wchar_t prof[MAX_PATH];
    if (!GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) return false;
    std::wstring path = std::wstring(prof) + L"\\.codex\\auth.json";
    std::string buf; bool whole = false;
    if (!ReadFileRange(path, 1 << 20, buf, whole) || buf.empty()) return false;
    JVal root; JParser P{ buf.data(), buf.data() + buf.size() };
    if (!P.parse(root)) return false;
    const JVal* toks = root.get("tokens");
    if (!toks || toks->t != JVal::Obj) return false;
    const JVal* at = toks->get("access_token");
    if (!at || at->t != JVal::Str || at->s.empty()) return false;
    token = ToWide(at->s);
    const JVal* aid = toks->get("account_id");
    if (aid && aid->t == JVal::Str && !aid->s.empty()) accountId = ToWide(aid->s);
    return true;
}

static bool ExtractCodexWham(const JVal& root, Result& r) {
    if (auto pt = root.get("plan_type")) if (pt->t == JVal::Str && !pt->s.empty()) r.extra = ToWide(pt->s);
    const JVal* rl = root.get("rate_limit");
    if (!rl || rl->t != JVal::Obj) return false;
    auto addWin = [&](const char* key, const wchar_t* defZh, const wchar_t* defEn) {
        const JVal* w = rl->get(key);
        if (!w || w->t != JVal::Obj) return;
        double used = NAN;
        if (auto u = w->get("used_percent")) NumOf(*u, used);
        if (std::isnan(used)) return;
        double secs = -1;
        if (auto ls = w->get("limit_window_seconds")) NumOf(*ls, secs);
        Item it;
        it.label = secs > 0 ? WindowLabelZh(secs / 60.0) : defZh;
        it.labelEn = secs > 0 ? WindowLabelEn(secs / 60.0) : defEn;
        it.remain = std::min(100.0, std::max(0.0, 100.0 - used));
        time_t rst = 0;
        if (auto ra = w->get("reset_at")) rst = TimeOf(*ra);
        if (!rst) {
            double after = -1;
            if (auto rf = w->get("reset_after_seconds")) NumOf(*rf, after);
            if (after >= 0) rst = time(nullptr) + (time_t)after;
        }
        it.reset = rst;
        r.items.push_back(std::move(it));
    };
    addWin("primary_window", L"5小时", L"5h");
    addWin("secondary_window", L"每周", L"Weekly");
    if (r.items.empty()) Extract(*rl, "", "", r.items);
    return !r.items.empty();
}

static bool WinHttpGet(const wchar_t* host, const wchar_t* path, const wchar_t* ua,
    const std::wstring& extraHeaders, std::string& body, DWORD& status) {
    status = 0; body.clear();
    HINTERNET hSes = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSes) return false;
    WinHttpSetTimeouts(hSes, 8000, 8000, 12000, 12000);
    bool ok = false;
    HINTERNET hCon = WinHttpConnect(hSes, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hCon) {
        HINTERNET hReq = WinHttpOpenRequest(hCon, L"GET", path,
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hReq) {
            if (WinHttpSendRequest(hReq, extraHeaders.c_str(), (DWORD)extraHeaders.size(), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD sz = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    char buf[4096]; DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        DWORD got = 0;
                        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                        if (!WinHttpReadData(hReq, buf, toRead, &got) || !got) break;
                        body.append(buf, got);
                        if (body.size() > (2u << 20)) break;
                    }
                    ok = !body.empty();
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hCon);
    }
    WinHttpCloseHandle(hSes);
    return ok;
}

static bool WinHttpRequest(const wchar_t* method, const std::wstring& fullUrl, const wchar_t* ua,
    const std::wstring& extraHeaders, const std::string& reqBody, std::string& respBody, DWORD& status) {
    status = 0; respBody.clear();
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[1024] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(fullUrl.c_str(), (DWORD)fullUrl.size(), 0, &uc) || !host[0]) return false;
    bool isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    if (!isHttps && uc.nScheme != INTERNET_SCHEME_HTTP) return false;
    if (!path[0]) wcscpy_s(path, L"/");

    HINTERNET hSes = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSes) return false;
    WinHttpSetTimeouts(hSes, 6000, 6000, 8000, 10000);
    bool ok = false;
    HINTERNET hCon = WinHttpConnect(hSes, host, uc.nPort, 0);
    if (hCon) {
        HINTERNET hReq = WinHttpOpenRequest(hCon, method, path,
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, isHttps ? WINHTTP_FLAG_SECURE : 0);
        if (hReq) {
            LPVOID bodyPtr = reqBody.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)reqBody.data();
            DWORD bodyLen = (DWORD)reqBody.size();
            if (WinHttpSendRequest(hReq, extraHeaders.c_str(), (DWORD)extraHeaders.size(), bodyPtr, bodyLen, bodyLen, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD sz = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
                if (status >= 200 && status < 300) {
                    char buf[4096]; DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        DWORD got = 0;
                        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                        if (!WinHttpReadData(hReq, buf, toRead, &got) || !got) break;
                        respBody.append(buf, got);
                        if (respBody.size() > (2u << 20)) break;
                    }
                    ok = true;
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hCon);
    }
    WinHttpCloseHandle(hSes);
    return ok;
}

static std::wstring JoinRelayUrl(std::wstring base, const wchar_t* path) {
    while (!base.empty() && (base.back() == L'/' || base.back() == L' ' || base.back() == L'\t')) base.pop_back();
    while (!base.empty() && (base.front() == L' ' || base.front() == L'\t')) base.erase(0, 1);
    return base + path;
}

static bool FetchCodexApi(Result& r, std::wstring& errZh, std::wstring& errEn) {
    std::wstring token, accountId;
    if (!LoadCodexAuth(token, accountId)) { errZh = L"无 auth.json 令牌"; errEn = L"No auth.json token"; return false; }
    std::wstring hdrs = L"Authorization: Bearer " + token + L"\r\nAccept: application/json\r\n";
    if (!accountId.empty()) hdrs += L"ChatGPT-Account-Id: " + accountId + L"\r\n";
    std::string body; DWORD status = 0;
    if (!WinHttpGet(L"chatgpt.com", L"/backend-api/wham/usage", L"codex_cli_rs", hdrs, body, status)) {
        wchar_t bz[64], be[64];
        if (status == 401 || status == 403) {
            swprintf_s(bz, L"登录失效(HTTP %lu)", status);
            swprintf_s(be, L"Auth expired (HTTP %lu)", status);
        } else if (status > 0) {
            swprintf_s(bz, L"HTTP %lu", status);
            swprintf_s(be, L"HTTP %lu", status);
        } else {
            wcscpy_s(bz, L"网络不可达");
            wcscpy_s(be, L"Network unreachable");
        }
        errZh = bz; errEn = be;
        return false;
    }
    JVal root; JParser P{ body.data(), body.data() + body.size() };
    if (!P.parse(root) || !ExtractCodexWham(root, r)) {
        errZh = L"接口格式变化"; errEn = L"Unexpected API format";
        return false;
    }
    r.ok = true;
    r.dataTime = time(nullptr);
    return true;
}

static std::wstring GetEnvStr(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring s(n, L'\0');
    GetEnvironmentVariableW(name, &s[0], n);
    s.resize(wcslen(s.c_str()));
    return s;
}

static std::wstring CurrencySym(const std::string& cur) {
    if (cur == "CNY" || cur == "RMB") return L"¥";
    if (cur == "USD") return L"$";
    if (cur == "EUR") return L"€";
    return ToWide(cur) + L" ";
}

static Result FetchDeepSeek(const std::wstring& cfgKey, double lowBal, double budget) {
    Result r;
    std::wstring key = cfgKey.empty() ? GetEnvStr(L"DEEPSEEK_API_KEY") : cfgKey;
    if (key.empty()) {
        r.status = L"请在 ini 填 ApiKey 或设 DEEPSEEK_API_KEY";
        r.statusEn = L"Set ApiKey in ini or DEEPSEEK_API_KEY";
        return r;
    }
    std::wstring hdrs = L"Authorization: Bearer " + key + L"\r\nAccept: application/json\r\n";
    std::string body; DWORD status = 0;
    if (!WinHttpGet(L"api.deepseek.com", L"/user/balance", L"UsageWidget/1.0", hdrs, body, status)) {
        wchar_t bz[64], be[64];
        if (status == 401 || status == 403) {
            swprintf_s(bz, L"API Key 无效(HTTP %lu)", status);
            swprintf_s(be, L"Invalid API key (HTTP %lu)", status);
        } else if (status > 0) {
            swprintf_s(bz, L"请求失败(HTTP %lu)", status);
            swprintf_s(be, L"Request failed (HTTP %lu)", status);
        } else {
            wcscpy_s(bz, L"网络不可达");
            wcscpy_s(be, L"Network unreachable");
        }
        r.status = bz; r.statusEn = be;
        return r;
    }
    JVal root; JParser P{ body.data(), body.data() + body.size() };
    if (!P.parse(root)) { r.status = L"接口返回格式异常"; r.statusEn = L"Invalid API response"; return r; }
    bool avail = true;
    if (auto ia = root.get("is_available")) if (ia->t == JVal::Bool) avail = ia->b;
    r.extra = avail ? L"可用" : L"余额不足";
    r.extraEn = avail ? L"Available" : L"Low balance";
    const JVal* infos = root.get("balance_infos");
    if (infos && infos->t == JVal::Arr) {
        bool multi = infos->a.size() > 1;
        for (const auto& info : infos->a) {
            if (info.t != JVal::Obj) continue;
            std::string cur = "CNY";
            if (auto c = info.get("currency")) if (c->t == JVal::Str && !c->s.empty()) cur = c->s;
            double total = 0, granted = 0, topped = 0;
            if (auto t = info.get("total_balance")) NumOf(*t, total);
            if (auto g = info.get("granted_balance")) NumOf(*g, granted);
            if (auto tp = info.get("topped_up_balance")) NumOf(*tp, topped);
            std::wstring sym = CurrencySym(cur);
            wchar_t valBuf[64], subZh[96], subEn[96];
            swprintf_s(valBuf, L"%s%.2f", sym.c_str(), total);
            if (granted > 0.005) {
                swprintf_s(subZh, L"赠 %s%.2f · 充 %s%.2f", sym.c_str(), granted, sym.c_str(), topped);
                swprintf_s(subEn, L"Bonus %s%.2f · Top-up %s%.2f", sym.c_str(), granted, sym.c_str(), topped);
            } else {
                swprintf_s(subZh, L"充值 %s%.2f", sym.c_str(), topped);
                swprintf_s(subEn, L"Top-up %s%.2f", sym.c_str(), topped);
            }
            Item it;
            it.label = multi ? (L"余额 (" + ToWide(cur) + L")") : L"余额";
            it.labelEn = multi ? (L"Balance (" + ToWide(cur) + L")") : L"Balance";
            it.valueText = valBuf;
            it.subText = subZh; it.subTextEn = subEn;
            it.isBalance = true; it.avail = avail; it.currency = cur;
            it.balance = total; it.grantedBal = granted; it.toppedBal = topped;
            double thresh = lowBal > 0 ? lowBal : 10.0;
            it.showBar = (budget > 0);
            if (!avail || total <= thresh) it.remain = 10.0;
            else if (total <= thresh * 2.0) it.remain = 35.0;
            else it.remain = 100.0;
            if (budget > 0 && avail && total > thresh)
                it.remain = std::min(100.0, std::max(0.0, total / budget * 100.0));
            r.items.push_back(std::move(it));
        }
    }
    if (r.items.empty()) { r.status = L"接口中无余额信息"; r.statusEn = L"No balance data in response"; return r; }
    r.ok = true;
    r.dataTime = time(nullptr);
    return r;
}

static bool LoadClaudeToken(const std::wstring& credPath, const std::wstring& cfgToken, std::wstring& token) {
    if (!cfgToken.empty()) { token = cfgToken; return true; }
    token = GetEnvStr(L"CLAUDE_CODE_OAUTH_TOKEN");
    if (!token.empty()) return true;
    std::string buf; bool whole = false;
    if (!ReadFileRange(credPath, 1 << 20, buf, whole) || buf.empty()) return false;
    JVal root; JParser P{ buf.data(), buf.data() + buf.size() };
    if (!P.parse(root)) return false;
    const JVal* oauth = root.get("claudeAiOauth");
    if (oauth && oauth->t == JVal::Obj) {
        if (auto at = oauth->get("accessToken")) if (at->t == JVal::Str && !at->s.empty()) {
            token = ToWide(at->s);
            return true;
        }
    }
    if (auto at = root.get("access_token")) if (at->t == JVal::Str && !at->s.empty()) {
        token = ToWide(at->s);
        return true;
    }
    return false;
}

static Result FetchClaude(const std::wstring& credPath, const std::wstring& cfgToken) {
    Result r;
    std::wstring token;
    if (!LoadClaudeToken(credPath, cfgToken, token)) {
        r.status = L"未登录 Claude（运行 claude login 或填 Token）";
        r.statusEn = L"Not signed in (claude login or set Token)";
        return r;
    }
    std::wstring hdrs = L"Authorization: Bearer " + token
        + L"\r\nanthropic-beta: oauth-2025-04-20\r\nAccept: application/json\r\n";
    std::string body; DWORD status = 0;
    if (!WinHttpGet(L"api.anthropic.com", L"/api/oauth/usage", L"claude-code/2.0.31", hdrs, body, status)) {
        wchar_t bz[96], be[96];
        if (status == 401 || status == 403) {
            swprintf_s(bz, L"登录失效(HTTP %lu)，请重新 claude login", status);
            swprintf_s(be, L"Auth expired (HTTP %lu), re-run claude login", status);
        } else if (status == 429) {
            wcscpy_s(bz, L"请求过于频繁(HTTP 429)");
            wcscpy_s(be, L"Rate limited (HTTP 429)");
        } else if (status > 0) {
            swprintf_s(bz, L"请求失败(HTTP %lu)", status);
            swprintf_s(be, L"Request failed (HTTP %lu)", status);
        } else {
            wcscpy_s(bz, L"网络不可达");
            wcscpy_s(be, L"Network unreachable");
        }
        r.status = bz; r.statusEn = be;
        return r;
    }
    JVal root; JParser P{ body.data(), body.data() + body.size() };
    if (!P.parse(root)) { r.status = L"接口返回格式异常"; r.statusEn = L"Invalid API response"; return r; }
    auto addBucket = [&](const char* key, const wchar_t* labelZh, const wchar_t* labelEn) {
        const JVal* obj = root.get(key);
        if (!obj || obj->t != JVal::Obj) return;
        double used = NAN;
        if (auto u = obj->get("utilization")) NumOf(*u, used);
        if (std::isnan(used)) return;
        Item it;
        it.label = labelZh; it.labelEn = labelEn;
        it.remain = std::min(100.0, std::max(0.0, 100.0 - used));
        if (auto rt = obj->get("resets_at")) it.reset = TimeOf(*rt);
        r.items.push_back(std::move(it));
    };
    addBucket("five_hour", L"5小时", L"5h");
    addBucket("seven_day", L"每周", L"Weekly");
    addBucket("seven_day_opus", L"Opus 每周", L"Opus Weekly");
    addBucket("seven_day_sonnet", L"Sonnet 每周", L"Sonnet Weekly");
    if (const JVal* ex = root.get("extra_usage")) if (ex->t == JVal::Obj) {
        bool en = false;
        if (auto e = ex->get("is_enabled")) if (e->t == JVal::Bool) en = e->b;
        double used = NAN;
        if (en) if (auto u = ex->get("utilization")) NumOf(*u, used);
        if (en && !std::isnan(used)) {
            Item it;
            it.label = L"额外额度"; it.labelEn = L"Extra Usage";
            it.remain = std::min(100.0, std::max(0.0, 100.0 - used));
            r.items.push_back(std::move(it));
        }
    }
    if (r.items.empty()) { r.status = L"接口中暂无额度信息"; r.statusEn = L"No quota data in response"; return r; }
    r.ok = true;
    r.dataTime = time(nullptr);
    return r;
}

static Result FetchCodex(const std::wstring& base, const std::wstring& lastPath, FILETIME lastMt) {
    // 优先走实时接口（读取 auth.json 的令牌查询 chatgpt.com/backend-api/wham/usage）
    Result apiRes; std::wstring errZh, errEn;
    if (FetchCodexApi(apiRes, errZh, errEn)) return apiRes;

    // 实时查询失败时回退到本地会话日志，并诚实标注来源
    Result r;
    auto c = CodexCandidates(base, 8);
    if (c.empty()) {
        r.status = errZh + L"，且无本地日志";
        r.statusEn = errEn + L", no local logs";
        return r;
    }
    r.codexPath = c[0].path; r.codexMt = c[0].mt;
    for (auto& f : c) {
        std::string buf; bool whole;
        if (!ReadFileRange(f.path, 1 << 20, buf, whole)) continue;
        if (FindRateLimits(buf, r)) {
            r.ok = true;
            r.status = L"实时失败(" + errZh + L")，已用本地";
            r.statusEn = L"Live failed (" + errEn + L"), using local";
            return r;
        }
        if (!whole && ReadFileRange(f.path, 64u << 20, buf, whole) && FindRateLimits(buf, r)) {
            r.ok = true;
            r.status = L"实时失败(" + errZh + L")，已用本地";
            r.statusEn = L"Live failed (" + errEn + L"), using local";
            return r;
        }
    }
    r.status = errZh + L"，且本地无额度记录";
    r.statusEn = errEn + L", no quota in logs";
    return r;
}

static bool RunCapture(const std::wstring& cmd, std::string& out, DWORD& code, bool& timedOut, DWORD timeoutMs) {
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{ sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    si.hStdInput = nul; si.hStdOutput = wr; si.hStdError = wr;
    wchar_t comspec[MAX_PATH];
    if (!GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH)) wcscpy_s(comspec, L"cmd.exe");
    std::wstring cl = L"\"" + std::wstring(comspec) + L"\" /d /s /c \"" + cmd + L"\"";
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(nullptr, &cl[0], nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); CloseHandle(job); return false; }
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread); CloseHandle(pi.hThread);
    ULONGLONG t0 = GetTickCount64();
    char buf[4096]; int idleAfterExit = 0; timedOut = false;
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail) {
            DWORD n = 0;
            if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof(buf)), &n, nullptr) || !n) break;
            out.append(buf, n);
            if (out.size() > (8u << 20)) break;
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0 && ++idleAfterExit > 20) break;
        if (GetTickCount64() - t0 > timeoutMs) { timedOut = true; break; }
        Sleep(50);
    }
    WaitForSingleObject(pi.hProcess, timedOut ? 0 : 3000);
    code = 0; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(rd);
    CloseHandle(job);  // 结束整个进程树，避免残留
    return true;
}

static bool ExtractAntigravity(const JVal& root, std::vector<Item>& out) {
    const JVal* cmd = root.get("command");
    const JVal* data = cmd ? cmd->get("data") : nullptr;
    const JVal* groups = data ? data->get("groups") : nullptr;
    if (!groups || groups->t != JVal::Arr || groups->a.empty()) return false;
    auto winOrder = [](const std::string& w) {
        std::string k = NormKey(w);
        if (In(k, { "5h", "5hour", "5hours", "fivehour", "fivehours" })) return 0;
        if (In(k, { "daily", "day", "1d", "24h" })) return 1;
        if (In(k, { "weekly", "week", "7d", "1w" })) return 2;
        return 3;
    };
    for (const auto& g : groups->a) {
        if (g.t != JVal::Obj) continue;
        const JVal* gn = g.get("name");
        const JVal* buckets = g.get("buckets");
        if (!buckets || buckets->t != JVal::Arr) continue;
        std::string gname = (gn && gn->t == JVal::Str) ? gn->s : "";
        std::string low = NormKey(gname);
        std::wstring shortName;
        if (low.find("gemini") != std::string::npos) shortName = L"Gemini";
        else if (low.find("claude") != std::string::npos) shortName = L"Claude";
        else shortName = ToWide(gname);

        struct BItem { int order; Item it; };
        std::vector<BItem> bList;
        for (const auto& b : buckets->a) {
            if (b.t != JVal::Obj) continue;
            double frac = NAN;
            if (auto rf = b.get("remaining_fraction")) NumOf(*rf, frac);
            if (std::isnan(frac)) continue;
            std::string wStr;
            if (auto w = b.get("window")) if (w->t == JVal::Str) wStr = w->s;
            std::wstring winZh = wStr.empty() ? L"" : WindowLabelStrZh(wStr);
            std::wstring winEn = wStr.empty() ? L"" : WindowLabelStrEn(wStr);
            Item it;
            it.label = shortName.empty() ? winZh : (winZh.empty() ? shortName : (shortName + L" " + winZh));
            it.labelEn = shortName.empty() ? winEn : (winEn.empty() ? shortName : (shortName + L" " + winEn));
            it.remain = std::min(100.0, std::max(0.0, frac * 100.0));
            if (auto rt = b.get("reset_time")) it.reset = TimeOf(*rt);
            bList.push_back({ winOrder(wStr), std::move(it) });
        }
        std::stable_sort(bList.begin(), bList.end(), [](const BItem& a, const BItem& b) { return a.order < b.order; });
        for (auto& bi : bList) out.push_back(std::move(bi.it));
    }
    return !out.empty();
}

static int TzAbbrOffsetMin(const std::string& s) {
    if (s.find("HKT") != std::string::npos || s.find("CST") != std::string::npos ||
        s.find("SGT") != std::string::npos || s.find("BJT") != std::string::npos) return 8 * 60;
    if (s.find("JST") != std::string::npos || s.find("KST") != std::string::npos) return 9 * 60;
    if (s.find("UTC") != std::string::npos || s.find("GMT") != std::string::npos) return 0;
    if (s.find("PDT") != std::string::npos) return -7 * 60;
    if (s.find("PST") != std::string::npos) return -8 * 60;
    if (s.find("EDT") != std::string::npos) return -4 * 60;
    if (s.find("EST") != std::string::npos) return -5 * 60;
    return 99999;
}

static time_t ParseMuseTime(const std::string& s) {
    if (s.find('T') != std::string::npos) {
        if (time_t iso = ParseIso(s)) return iso;
    }
    int Y, M, D, h = 0, m = 0; double sec = 0;
    int got = sscanf_s(s.c_str(), "%d-%d-%d %d:%d:%lf", &Y, &M, &D, &h, &m, &sec);
    if (got >= 5) {
        struct tm t = {}; t.tm_year = Y - 1900; t.tm_mon = M - 1; t.tm_mday = D;
        t.tm_hour = h; t.tm_min = m; t.tm_sec = (int)sec;
        int tzOffMin = TzAbbrOffsetMin(s);
        if (tzOffMin != 99999) return _mkgmtime(&t) - (time_t)tzOffMin * 60;
        if (time_t iso = ParseIso(s)) return iso;
        t.tm_isdst = -1;
        return mktime(&t);
    }
    if (time_t iso = ParseIso(s)) return iso;

    // 兼容英文日期格式（如 "Dec 30 at 1:41 AM HKT"）
    static const char* MONTHS[] = { "jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec" };
    char monBuf[16] = {};
    int day = 0, hh = 0, mm = 0;
    if (sscanf_s(s.c_str(), "%15[A-Za-z] %d at %d:%d", monBuf, (unsigned)sizeof(monBuf), &day, &hh, &mm) >= 4 ||
        sscanf_s(s.c_str(), "%15[A-Za-z] %d, %d:%d", monBuf, (unsigned)sizeof(monBuf), &day, &hh, &mm) >= 4) {
        std::string ml;
        for (char c : std::string(monBuf)) ml += (char)tolower((unsigned char)c);
        int mon = -1;
        for (int i = 0; i < 12; ++i) if (ml.rfind(MONTHS[i], 0) == 0) { mon = i; break; }
        if (mon >= 0 && day >= 1 && day <= 31) {
            if (s.find("PM") != std::string::npos || s.find("pm") != std::string::npos) {
                if (hh < 12) hh += 12;
            } else if (s.find("AM") != std::string::npos || s.find("am") != std::string::npos) {
                if (hh == 12) hh = 0;
            }
            int tzOffMin = TzAbbrOffsetMin(s);
            if (tzOffMin == 99999) tzOffMin = 8 * 60;
            time_t now = time(nullptr);
            time_t adj = now + (time_t)tzOffMin * 60;
            struct tm nt = {}; gmtime_s(&nt, &adj);
            struct tm t = {};
            t.tm_year = nt.tm_year; t.tm_mon = mon; t.tm_mday = day;
            t.tm_hour = hh; t.tm_min = mm; t.tm_sec = 0;
            time_t res = _mkgmtime(&t) - (time_t)tzOffMin * 60;
            if (now - res > 60 * 86400) {
                t.tm_year += 1;
                res = _mkgmtime(&t) - (time_t)tzOffMin * 60;
            }
            return res;
        }
    }
    return 0;
}

static std::wstring FormatTokensNum(double n) {
    wchar_t b[32];
    auto fmt = [&](double val, const wchar_t* unit) {
        if (std::fabs(val - std::round(val)) < 0.05) swprintf_s(b, L"%.0f%s", val, unit);
        else swprintf_s(b, L"%.1f%s", val, unit);
    };
    if (n >= 1e9) fmt(n / 1e9, L"B");
    else if (n >= 1e6) fmt(n / 1e6, L"M");
    else if (n >= 1e3) fmt(n / 1e3, L"K");
    else swprintf_s(b, L"%.0f", n);
    return b;
}

static bool ExtractMuse(const JVal& root, Result& r) {
    const JVal* weekly = root.get("weekly");
    const JVal* perm = root.get("permanent");
    if ((!weekly || weekly->t != JVal::Obj) && (!perm || perm->t != JVal::Obj)) return false;
    if (auto p = root.get("plan")) if (p->t == JVal::Str && !p->s.empty()) {
        r.extra = r.extraEn = ToWide(p->s);
    }
    auto getRemain = [](const JVal* obj) -> double {
        double rem = NAN;
        if (auto rp = obj->get("remainingPercent")) NumOf(*rp, rem);
        if (std::isnan(rem)) {
            double used = NAN;
            if (auto up = obj->get("usedPercent")) NumOf(*up, used);
            if (!std::isnan(used)) rem = 100.0 - used;
        }
        return rem;
    };
    if (weekly && weekly->t == JVal::Obj) {
        double rem = getRemain(weekly);
        if (!std::isnan(rem)) {
            Item it;
            it.label = L"每周";
            it.labelEn = L"Weekly";
            it.remain = std::min(100.0, std::max(0.0, rem));
            const JVal* rs = weekly->get("reset");
            if (!rs) rs = root.get("weeklyReset");
            if (rs) {
                if (rs->t == JVal::Str) it.reset = ParseMuseTime(rs->s);
                else it.reset = TimeOf(*rs);
            }
            r.items.push_back(std::move(it));
        }
    }
    if (perm && perm->t == JVal::Obj) {
        double rem = getRemain(perm);
        if (!std::isnan(rem)) {
            Item it;
            it.label = L"永久";
            it.labelEn = L"Permanent";
            it.remain = std::min(100.0, std::max(0.0, rem));
            double tok = NAN, tot = NAN;
            if (auto tk = perm->get("remainingTokens")) NumOf(*tk, tok);
            if (auto tt = perm->get("totalTokens")) NumOf(*tt, tot);
            if (std::isnan(tot)) if (auto lt = perm->get("limitTokens")) NumOf(*lt, tot);
            if (std::isnan(tot) && !std::isnan(tok) && rem > 0.0) tot = tok / (rem / 100.0);
            if (!std::isnan(tok) && tok >= 0) {
                it.remainingTokens = tok;
                if (!std::isnan(tot) && tot > 0) {
                    it.totalTokens = tot;
                    it.subText = it.subTextEn = FormatTokensNum(tok) + L" / " + FormatTokensNum(tot);
                } else {
                    it.subText = it.subTextEn = FormatTokensNum(tok) + L" tokens";
                }
            }
            r.items.push_back(std::move(it));
        }
    }
    return !r.items.empty();
}

static Result FetchCli(const std::wstring& cmd, const std::wstring& rawPath) {
    Result r;
    std::string out; DWORD code = 0; bool timedOut = false;
    if (!RunCapture(cmd, out, code, timedOut, 90000)) { r.status = L"无法启动命令"; r.statusEn = L"Failed to start command"; return r; }
    if (!rawPath.empty()) {
        HANDLE h = CreateFileW(rawPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, out.data(), (DWORD)out.size(), &w, nullptr); CloseHandle(h); }
    }
    size_t j = 0;
    for (int tries = 0; tries < 50 && (j = out.find_first_of("{[", j)) != std::string::npos; ++tries, ++j) {
        JVal root; JParser P{ out.data() + j, out.data() + out.size() };
        if (!P.parse(root)) continue;
        if (!ExtractAntigravity(root, r.items) && !ExtractMuse(root, r)) Extract(root, "", "", r.items);
        if (!r.items.empty()) { r.ok = true; r.dataTime = time(nullptr); return r; }
    }
    std::wstring tool = cmd.substr(0, cmd.find(L' '));
    std::wstring w = ToWide(out);
    if (code == 9009 || w.find(L"不是内部或外部命令") != std::wstring::npos || w.find(L"is not recognized") != std::wstring::npos) {
        r.status = L"未安装 " + tool + L" CLI";
        r.statusEn = tool + L" CLI not installed";
        return r;
    }
    if (timedOut) { r.status = L"命令超时"; r.statusEn = L"Command timed out"; return r; }
    size_t s = 0;
    while (s < w.size()) {
        size_t e = w.find(L'\n', s); if (e == std::wstring::npos) e = w.size();
        std::wstring line = w.substr(s, e - s);
        while (!line.empty() && iswspace(line.back())) line.pop_back();
        while (!line.empty() && iswspace(line.front())) line.erase(0, 1);
        if (!line.empty()) { r.status = line; r.statusEn = line; break; }
        s = e + 1;
    }
    if (r.status.empty()) {
        wchar_t bz[64], be[64];
        swprintf_s(bz, L"无输出（退出码 %lu）", code);
        swprintf_s(be, L"No output (exit %lu)", code);
        r.status = bz; r.statusEn = be;
    }
    return r;
}

static time_t FileMtimeUnix(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
    ULARGE_INTEGER ui;
    ui.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    ui.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    if (ui.QuadPart < 116444736000000000ULL) return 0;
    return (time_t)((ui.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static std::string SourceSlug(const std::wstring& key) {
    std::string s = ToUtf8(key), out;
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') out += (char)(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') out += c;
    }
    return out;
}

static std::string ItemSlug(const Item& it, size_t idx) {
    std::string raw = ToUtf8(it.labelEn.empty() ? it.label : it.labelEn);
    std::string slug;
    bool prevDash = false;
    for (unsigned char c : raw) {
        if (c >= 'A' && c <= 'Z') { slug += (char)(c - 'A' + 'a'); prevDash = false; }
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) { slug += (char)c; prevDash = false; }
        else if (!slug.empty() && !prevDash) { slug += '-'; prevDash = true; }
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    if (slug.empty()) { char b[32]; snprintf(b, sizeof(b), "item-%zu", idx + 1); slug = b; }
    if (slug.size() > 48) slug.resize(48);
    return slug;
}

static std::string SerializeUnifiedJson(const std::string& source, const Result& r) {
    std::string j = "{\"schemaVersion\":1,\"source\":\"" + JsonEscape(source) + "\"";
    if (source == "deepseek") {
        std::string st = ToUtf8(r.extraEn.empty() ? r.extra : r.extraEn);
        if (!st.empty()) j += ",\"status\":\"" + JsonEscape(st) + "\"";
    } else {
        std::string pl = ToUtf8(r.extraEn.empty() ? r.extra : r.extraEn);
        if (!pl.empty()) j += ",\"plan\":\"" + JsonEscape(pl) + "\"";
    }
    std::string upd = FormatIsoUtc(r.dataTime ? r.dataTime : time(nullptr));
    if (!upd.empty()) j += ",\"updatedAt\":\"" + upd + "\"";

    j += ",\"items\":[";
    bool first = true;
    for (size_t i = 0; i < r.items.size() && i < 32; ++i) {
        const Item& it = r.items[i];
        if (!it.isBalance && it.remain < 0) continue;
        if (!first) j += ",";
        first = false;

        std::string id = ItemSlug(it, i);
        std::string lbl = ToUtf8(it.label.empty() ? L"额度" : it.label);
        std::string lblEn = ToUtf8(it.labelEn.empty() ? it.label : it.labelEn);
        const char* kind = it.isBalance ? "balance" : (!std::isnan(it.remainingTokens) ? "tokens" : "quota");

        j += "{\"id\":\"" + JsonEscape(id) + "\"";
        j += ",\"label\":\"" + JsonEscape(lbl) + "\"";
        if (!lblEn.empty()) j += ",\"labelEn\":\"" + JsonEscape(lblEn) + "\"";
        j += ",\"kind\":\""; j += kind; j += "\"";

        char nb[64];
        if (it.isBalance) {
            if (!it.currency.empty()) j += ",\"currency\":\"" + JsonEscape(it.currency) + "\"";
            if (!std::isnan(it.balance)) { snprintf(nb, sizeof(nb), "%.4f", it.balance); j += ",\"balance\":"; j += nb; }
            if (!std::isnan(it.grantedBal)) { snprintf(nb, sizeof(nb), "%.4f", it.grantedBal); j += ",\"grantedBalance\":"; j += nb; }
            if (!std::isnan(it.toppedBal)) { snprintf(nb, sizeof(nb), "%.4f", it.toppedBal); j += ",\"toppedUpBalance\":"; j += nb; }
            j += it.avail ? ",\"available\":true" : ",\"available\":false";
            if (!it.subText.empty()) j += ",\"subText\":\"" + JsonEscape(ToUtf8(it.subText)) + "\"";
            if (!it.subTextEn.empty()) j += ",\"subTextEn\":\"" + JsonEscape(ToUtf8(it.subTextEn)) + "\"";
        } else {
            double rem = std::min(100.0, std::max(0.0, it.remain));
            double used = std::min(100.0, std::max(0.0, 100.0 - rem));
            snprintf(nb, sizeof(nb), "%.2f", rem); j += ",\"remainingPercent\":"; j += nb;
            snprintf(nb, sizeof(nb), "%.2f", used); j += ",\"usedPercent\":"; j += nb;
            if (it.reset > 0) {
                std::string rst = FormatIsoUtc(it.reset);
                if (!rst.empty()) j += ",\"resetAt\":\"" + rst + "\"";
            }
            if (!std::isnan(it.remainingTokens) && it.remainingTokens >= 0) {
                snprintf(nb, sizeof(nb), "%.0f", std::round(it.remainingTokens));
                j += ",\"remainingTokens\":"; j += nb;
            }
            if (!std::isnan(it.totalTokens) && it.totalTokens > 0) {
                snprintf(nb, sizeof(nb), "%.0f", std::round(it.totalTokens));
                j += ",\"totalTokens\":"; j += nb;
            }
        }
        j += "}";
    }
    j += "]}";
    return first ? "" : j;
}

static bool UploadToRelay(const std::wstring& relayUrl, const std::wstring& writeKey,
    const std::string& source, const std::string& jsonBody, DWORD& status) {
    if (relayUrl.empty() || writeKey.empty() || source.empty() || jsonBody.empty()) return false;
    std::wstring path = L"/api/v1/usage/" + ToWide(source);
    std::wstring url = JoinRelayUrl(relayUrl, path.c_str());
    std::wstring hdrs = L"Authorization: Bearer " + writeKey
        + L"\r\nContent-Type: application/json\r\nAccept: application/json\r\n";
    std::string resp;
    return WinHttpRequest(L"PUT", url, L"UsageWidget/1.0", hdrs, jsonBody, resp, status);
}

// ============================================================ 全局状态
enum { KIND_CODEX = 0, KIND_CLI = 1, KIND_DEEPSEEK = 2, KIND_CLAUDE = 3 };
struct Source {
    std::wstring key, title; int kind; bool enabled = true;
    std::wstring arg;               // codex: sessions 目录；cli: 命令；deepseek: ApiKey；claude: credentials 路径
    std::wstring arg2;              // claude: 可选 AccessToken
    double num1 = 10.0, num2 = 0.0; // deepseek: LowBalance, Budget
    COLORREF accent;
    Result res; bool hasRes = false, busy = false;
    ULONGLONG lastStart = 0;
    std::wstring codexPath; FILETIME codexMt = {};
    // 中转站后台上传状态（静默重试 + 指数退避，不影响界面显示）
    bool uploading = false;
    ULONGLONG lastUploadOk = 0, nextUploadAfter = 0;
    int uploadFailCount = 0;
};

static HWND g_hwnd;
static UINT g_dpi = 96;
static HFONT g_fTitle, g_fText, g_fSmall, g_fPct;
static std::wstring g_dir, g_ini;
static std::vector<Source> g_src;
static int g_cliMin = 5, g_bgAlpha = 235, g_width = 280;
static std::wstring g_relayUrl, g_relayWriteKey, g_relayExclude;
static bool g_relayUpload = false;
static int g_relayUploadMin = 5;
static bool g_top = true, g_light = false, g_compact = false, g_btnHover = false;
static RECT g_toggleRc = {};
static int g_curW = 280, g_curH = 120;
static std::wstring g_bgPath;
static std::vector<BYTE> g_bgScaled; // 缓存缩放后的 32bpp BGRA 背景图
static int g_bgCacheW = 0, g_bgCacheH = 0;
static std::wstring g_bgCachePath;

#define WM_APP_RESULT (WM_APP + 1)
#define WM_APP_UPLOAD_DONE (WM_APP + 2)
enum {
    ID_REFRESH = 1, ID_COMPACT, ID_TOP, ID_LIGHT, ID_BG_PICK, ID_BG_CLEAR,
    ID_LANG_ZH, ID_LANG_EN, ID_AUTORUN, ID_CONFIG, ID_FOLDER, ID_EXIT,
    ID_SRC_BASE = 100,
    ID_MOVE_UP_BASE = 200,
    ID_MOVE_DOWN_BASE = 250,
    ID_MOVE_TOP_BASE = 300,
    ID_MOVE_BOTTOM_BASE = 350,
    ID_BG_ALPHA_BASE = 400,
    ID_REFRESH_MIN_BASE = 450
};
static const int BG_ALPHA_PCTS[] = { 100, 85, 70, 50, 30, 15, 0 };
static const int BG_ALPHA_COUNT = (int)(sizeof(BG_ALPHA_PCTS) / sizeof(BG_ALPHA_PCTS[0]));
static const int REFRESH_MINS[] = { 1, 3, 5, 10, 15, 30, 60 };
static const int REFRESH_MIN_COUNT = (int)(sizeof(REFRESH_MINS) / sizeof(REFRESH_MINS[0]));

static int S(int v) { return MulDiv(v, (int)g_dpi, 96); }

struct Theme { COLORREF bg, text, dim, track, line, good, warn, bad; };
static const Theme THEME_DARK = {
    RGB(30, 30, 36), RGB(230, 230, 235), RGB(139, 139, 150),
    RGB(54, 54, 62), RGB(48, 48, 56),
    RGB(63, 185, 80), RGB(210, 153, 34), RGB(248, 81, 73)
};
static const Theme THEME_LIGHT = {
    RGB(252, 252, 254), RGB(24, 24, 28), RGB(96, 98, 108),
    RGB(224, 226, 232), RGB(218, 220, 226),
    RGB(26, 148, 60), RGB(196, 128, 0), RGB(214, 48, 49)
};
static const Theme& T() { return g_light ? THEME_LIGHT : THEME_DARK; }
static COLORREF LevelColor(double r) { const Theme& th = T(); return r >= 50 ? th.good : (r >= 20 ? th.warn : th.bad); }

static std::wstring FmtLeft(time_t secs) {
    wchar_t b[48];
    long long m = (secs + 59) / 60;
    if (g_en) {
        if (m < 60) swprintf_s(b, L"%lldm", m);
        else if (m < 1440) swprintf_s(b, L"%lldh %02lldm", m / 60, m % 60);
        else swprintf_s(b, L"%lldd %lldh", m / 1440, (m % 1440) / 60);
    } else {
        if (m < 60) swprintf_s(b, L"%lld分", m);
        else if (m < 1440) swprintf_s(b, L"%lld时%02lld分", m / 60, m % 60);
        else swprintf_s(b, L"%lld天%lld时", m / 1440, (m % 1440) / 60);
    }
    return b;
}
static std::wstring FmtAgo(time_t t) {
    long long d = (long long)(time(nullptr) - t);
    wchar_t b[48];
    if (g_en) {
        if (d < 60) return L"just now";
        if (d < 3600) swprintf_s(b, L"%lldm ago", d / 60);
        else if (d < 86400) swprintf_s(b, L"%lldh ago", d / 3600);
        else swprintf_s(b, L"%lldd ago", d / 86400);
    } else {
        if (d < 60) return L"刚刚";
        if (d < 3600) swprintf_s(b, L"%lld分钟前", d / 60);
        else if (d < 86400) swprintf_s(b, L"%lld小时前", d / 3600);
        else swprintf_s(b, L"%lld天前", d / 86400);
    }
    return b;
}

// ============================================================ 配置
static std::wstring IniStr(const wchar_t* sec, const wchar_t* key, const wchar_t* def) {
    wchar_t b[1024]; GetPrivateProfileStringW(sec, key, def, b, 1024, g_ini.c_str()); return b;
}
static int IniInt(const wchar_t* sec, const wchar_t* key, int def) { return (int)GetPrivateProfileIntW(sec, key, def, g_ini.c_str()); }
static void IniSetInt(const wchar_t* sec, const wchar_t* key, int v) {
    wchar_t b[32]; swprintf_s(b, L"%d", v); WritePrivateProfileStringW(sec, key, b, g_ini.c_str());
}

static void EnsureIni() {
    if (GetFileAttributesW(g_ini.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    const wchar_t* text =
        L"\xFEFF; UsageWidget 配置文件（修改后右键 → 立即刷新 或重启生效）\r\n"
        L"[General]\r\n"
        L"; 置顶 1/0；浅色主题(白底黑字) 1/0；Compact=1 为精简浏览；Language=zh/en；BgOpacity 为背景不透明度(0-255)；BackgroundImage 为自选背景图路径\r\n"
        L"; Order 为各模型显示顺序（也可直接在右键菜单 → 排序 中调整）\r\n"
        L"TopMost=1\r\nCompact=0\r\nLightTheme=0\r\nLanguage=zh\r\nBgOpacity=235\r\nBackgroundImage=\r\nWidth=280\r\nCliRefreshMinutes=5\r\nOrder=Codex,Antigravity,Muse,DeepSeek,Claude\r\nX=-1\r\nY=-1\r\n\r\n"
        L"[Codex]\r\nEnabled=1\r\n; 留空 = %USERPROFILE%\\.codex\\sessions\r\nSessionsDir=\r\n\r\n"
        L"[Antigravity]\r\nEnabled=1\r\n; 官方文档：agy usage --json（Antigravity CLI v1.5.22+）\r\nCommand=agy usage --json\r\n\r\n"
        L"[Muse]\r\nEnabled=0\r\n; Meta Muse Code CLI；若命令不同请在此修改\r\nCommand=muse usage --json\r\n\r\n"
        L"[DeepSeek]\r\nEnabled=1\r\n; 留空则读取环境变量 DEEPSEEK_API_KEY\r\nApiKey=\r\n; 低余额阈值(默认10)；Budget>0 时同时显示进度条\r\nLowBalance=10\r\nBudget=0\r\n\r\n"
        L"[Claude]\r\nEnabled=1\r\n; 留空 = %USERPROFILE%\\.claude\\.credentials.json\r\nCredentialsFile=\r\n; 可选：直接填 OAuth Token（或设环境变量 CLAUDE_CODE_OAUTH_TOKEN）\r\nAccessToken=\r\n\r\n"
        L"[Relay]\r\n; 中转站地址（如 https://usage.example.com，留空则不上传）\r\nUrl=\r\n; 写密钥（仅需 WriteKey，上传失败静默指数退避重试，不影响界面显示）\r\nWriteKey=\r\n; 是否启用后台上传（1=启用，0=关闭）\r\nUploadEnabled=0\r\nUploadIntervalMinutes=5\r\n; 可选：不上传的来源（逗号分隔，如 Muse；留空则上传全部已启用来源）\r\nExcludeSources=\r\n";
    HANDLE h = CreateFileW(g_ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w; WriteFile(h, text, (DWORD)(wcslen(text) * sizeof(wchar_t)), &w, nullptr); CloseHandle(h);
}

static void LoadConfig() {
    EnsureIni();
    g_top = IniInt(L"General", L"TopMost", 1) != 0;
    g_compact = IniInt(L"General", L"Compact", 0) != 0;
    g_light = IniInt(L"General", L"LightTheme", 0) != 0;
    std::wstring lang = IniStr(L"General", L"Language", L"zh");
    g_en = (_wcsicmp(lang.c_str(), L"en") == 0);
    g_bgAlpha = std::min(255, std::max(0, IniInt(L"General", L"BgOpacity", IniInt(L"General", L"Opacity", 235))));
    g_bgPath = IniStr(L"General", L"BackgroundImage", L"");
    g_width = std::min(600, std::max(200, IniInt(L"General", L"Width", 280)));
    g_cliMin = std::max(1, IniInt(L"General", L"CliRefreshMinutes", 5));
    g_relayUrl = IniStr(L"Relay", L"Url", L"");
    g_relayWriteKey = IniStr(L"Relay", L"WriteKey", L"");
    g_relayUpload = IniInt(L"Relay", L"UploadEnabled", 0) != 0;
    g_relayUploadMin = std::max(1, IniInt(L"Relay", L"UploadIntervalMinutes", 5));
    g_relayExclude = IniStr(L"Relay", L"ExcludeSources", L"");
    if (g_hwnd) {
        SetWindowTextW(g_hwnd, Tr(L"额度监控", L"Usage Monitor"));
        SetWindowPos(g_hwnd, g_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    wchar_t prof[MAX_PATH]; GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
    std::vector<Source> v(5);
    v[0].key = L"Codex"; v[0].title = L"Codex"; v[0].kind = KIND_CODEX; v[0].accent = RGB(16, 163, 127);
    v[0].arg = IniStr(L"Codex", L"SessionsDir", L"");
    if (v[0].arg.empty()) v[0].arg = std::wstring(prof) + L"\\.codex\\sessions";
    v[1].key = L"Antigravity"; v[1].title = L"Antigravity"; v[1].kind = KIND_CLI; v[1].accent = RGB(66, 133, 244);
    v[1].arg = IniStr(L"Antigravity", L"Command", L"agy usage --json");
    v[2].key = L"Muse"; v[2].title = L"Meta Muse"; v[2].kind = KIND_CLI; v[2].accent = RGB(160, 110, 255);
    v[2].arg = IniStr(L"Muse", L"Command", L"muse usage --json");
    v[3].key = L"DeepSeek"; v[3].title = L"DeepSeek"; v[3].kind = KIND_DEEPSEEK; v[3].accent = RGB(77, 107, 254);
    v[3].arg = IniStr(L"DeepSeek", L"ApiKey", L"");
    v[3].num1 = _wtof(IniStr(L"DeepSeek", L"LowBalance", L"10").c_str());
    v[3].num2 = _wtof(IniStr(L"DeepSeek", L"Budget", L"0").c_str());
    v[4].key = L"Claude"; v[4].title = L"Claude"; v[4].kind = KIND_CLAUDE; v[4].accent = RGB(217, 119, 87);
    v[4].arg = IniStr(L"Claude", L"CredentialsFile", L"");
    if (v[4].arg.empty()) v[4].arg = std::wstring(prof) + L"\\.claude\\.credentials.json";
    v[4].arg2 = IniStr(L"Claude", L"AccessToken", L"");
    for (auto& s : v) s.enabled = IniInt(s.key.c_str(), L"Enabled", 1) != 0;
    // 按 key 保留已有结果，防止重排后数据错位
    for (auto& ns : v) {
        for (const auto& os : g_src) {
            if (os.key == ns.key) {
                ns.res = os.res; ns.hasRes = os.hasRes; ns.busy = os.busy;
                ns.lastStart = os.lastStart;
                ns.codexPath = os.codexPath; ns.codexMt = os.codexMt;
                ns.uploading = os.uploading; ns.lastUploadOk = os.lastUploadOk;
                ns.nextUploadAfter = os.nextUploadAfter; ns.uploadFailCount = os.uploadFailCount;
                break;
            }
        }
    }
    // 按 [General] Order= 排序（逗号分隔，大小写不敏感；未列出的追加在末尾）
    std::wstring orderStr = IniStr(L"General", L"Order", L"");
    if (!orderStr.empty()) {
        std::vector<Source> sorted;
        std::vector<bool> used(v.size(), false);
        size_t pos = 0;
        while (pos <= orderStr.size()) {
            size_t comma = orderStr.find(L',', pos);
            std::wstring tok = (comma == std::wstring::npos) ? orderStr.substr(pos) : orderStr.substr(pos, comma - pos);
            while (!tok.empty() && iswspace(tok.front())) tok.erase(0, 1);
            while (!tok.empty() && iswspace(tok.back())) tok.pop_back();
            if (!tok.empty()) {
                for (size_t i = 0; i < v.size(); ++i) {
                    if (!used[i] && _wcsicmp(v[i].key.c_str(), tok.c_str()) == 0) {
                        sorted.push_back(std::move(v[i]));
                        used[i] = true;
                        break;
                    }
                }
            }
            if (comma == std::wstring::npos) break;
            pos = comma + 1;
        }
        for (size_t i = 0; i < v.size(); ++i)
            if (!used[i]) sorted.push_back(std::move(v[i]));
        v.swap(sorted);
    }
    g_src.swap(v);
}

static void SaveOrder() {
    std::wstring o;
    for (size_t i = 0; i < g_src.size(); ++i) {
        if (i) o += L",";
        o += g_src[i].key;
    }
    WritePrivateProfileStringW(L"General", L"Order", o.c_str(), g_ini.c_str());
}

static std::wstring RegStr(HKEY root, const wchar_t* sub, const wchar_t* name) {
    DWORD type = 0, sz = 0;
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, &type, nullptr, &sz) != ERROR_SUCCESS || sz < 2) return L"";
    std::wstring s(sz / 2, L'\0');
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, &type, &s[0], &sz) != ERROR_SUCCESS) return L"";
    s.resize(wcslen(s.c_str()));
    if (type == REG_EXPAND_SZ) {
        wchar_t b[8192]; if (ExpandEnvironmentStringsW(s.c_str(), b, 8192)) s = b;
    }
    return s;
}
// 刷新 PATH，使得小部件运行期间新安装的 CLI 也能被找到
static void RefreshPath() {
    std::wstring m = RegStr(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", L"Path");
    std::wstring u = RegStr(HKEY_CURRENT_USER, L"Environment", L"Path");
    std::wstring p = m;
    if (!u.empty()) { if (!p.empty()) p += L';'; p += u; }
    if (!p.empty()) SetEnvironmentVariableW(L"PATH", p.c_str());
}

static const wchar_t* RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static bool AutorunEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, L"UsageWidget", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}
static void SetAutorun(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring v = L"\"" + std::wstring(exe) + L"\"";
        RegSetValueExW(k, L"UsageWidget", 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else RegDeleteValueW(k, L"UsageWidget");
    RegCloseKey(k);
}

// ============================================================ 获取调度
struct Task {
    std::wstring key; int kind; std::wstring arg, arg2, raw, lastPath; FILETIME lastMt; double num1, num2;
    std::wstring fallbackJson;
};
struct FetchMsg { std::wstring key; Result res; };
struct UploadTask { std::wstring key, url, writeKey; std::string source, body; };
struct UploadDoneMsg { std::wstring key; bool ok; };

static Result DoFetch(const Task& t) {
    if (t.kind == KIND_CODEX) return FetchCodex(t.arg, t.lastPath, t.lastMt);
    if (t.kind == KIND_DEEPSEEK) return FetchDeepSeek(t.arg, t.num1, t.num2);
    if (t.kind == KIND_CLAUDE) return FetchClaude(t.arg, t.arg2);
    Result r = FetchCli(t.arg, t.raw);
    if (r.ok && !t.fallbackJson.empty() && t.arg.find(L"muse-usage.json") != std::wstring::npos) {
        if (time_t mt = FileMtimeUnix(t.fallbackJson)) r.dataTime = mt;
    }
    return r;
}
static DWORD WINAPI Worker(LPVOID p) {
    std::unique_ptr<Task> t((Task*)p);
    FetchMsg* msg = new FetchMsg{ t->key, DoFetch(*t) };
    if (!PostMessageW(g_hwnd, WM_APP_RESULT, 0, (LPARAM)msg)) delete msg;
    return 0;
}
static DWORD WINAPI UploadWorker(LPVOID p) {
    std::unique_ptr<UploadTask> t((UploadTask*)p);
    DWORD status = 0;
    bool ok = UploadToRelay(t->url, t->writeKey, t->source, t->body, status);
    UploadDoneMsg* msg = new UploadDoneMsg{ t->key, ok };
    if (!PostMessageW(g_hwnd, WM_APP_UPLOAD_DONE, 0, (LPARAM)msg)) delete msg;
    return 0;
}
static bool IsUploadExcluded(const std::wstring& key) {
    if (g_relayExclude.empty()) return false;
    size_t pos = 0;
    while (pos <= g_relayExclude.size()) {
        size_t comma = g_relayExclude.find(L',', pos);
        std::wstring tok = (comma == std::wstring::npos) ? g_relayExclude.substr(pos) : g_relayExclude.substr(pos, comma - pos);
        while (!tok.empty() && iswspace(tok.front())) tok.erase(0, 1);
        while (!tok.empty() && iswspace(tok.back())) tok.pop_back();
        if (!tok.empty() && _wcsicmp(tok.c_str(), key.c_str()) == 0) return true;
        if (comma == std::wstring::npos) break;
        pos = comma + 1;
    }
    return false;
}
static void MaybeStartUpload(Source& s, bool force = false) {
    if (!g_relayUpload || g_relayUrl.empty() || g_relayWriteKey.empty()) return;
    if (!s.enabled || !s.hasRes || !s.res.ok || s.res.items.empty() || s.uploading) return;
    if (IsUploadExcluded(s.key)) return;
    ULONGLONG now = GetTickCount64();
    if (!force && now < s.nextUploadAfter) return;
    std::string slug = SourceSlug(s.key);
    std::string body = SerializeUnifiedJson(slug, s.res);
    if (body.empty()) return;
    UploadTask* t = new UploadTask{ s.key, g_relayUrl, g_relayWriteKey, std::move(slug), std::move(body) };
    s.uploading = true;
    HANDLE h = CreateThread(nullptr, 256 * 1024, UploadWorker, t, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) { s.uploading = false; delete t; } else CloseHandle(h);
}
static Task MakeTask(int i, bool force) {
    Source& s = g_src[i];
    std::wstring raw = (s.kind == KIND_CLI) ? (g_dir + L"\\raw_" + s.key + L".txt") : L"";
    std::wstring fallbackJson = (s.key == L"Muse") ? (g_dir + L"\\muse-usage.json") : L"";
    Task t{ s.key, s.kind, s.arg, s.arg2, raw, force ? L"" : s.codexPath, s.codexMt, s.num1, s.num2, fallbackJson };
    return t;
}
static void StartFetch(int i, bool force) {
    Source& s = g_src[i];
    if (!s.enabled || s.busy) return;
    if (s.kind == KIND_CLI) RefreshPath();
    Task* t = new Task(MakeTask(i, force));
    s.busy = true; s.lastStart = GetTickCount64();
    HANDLE h = CreateThread(nullptr, 256 * 1024, Worker, t, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) { s.busy = false; delete t; } else CloseHandle(h);
}
static void ApplyResult(Source& s, Result&& r) {
    if (r.unchanged) return;
    if (s.kind == KIND_CODEX && !r.codexPath.empty()) { s.codexPath = r.codexPath; s.codexMt = r.codexMt; }
    if (!r.ok && s.hasRes && s.res.ok) {
        s.res.status = L"刷新失败：" + r.status;
        s.res.statusEn = L"Refresh failed: " + (r.statusEn.empty() ? r.status : r.statusEn);
        return;
    }
    s.res = std::move(r); s.hasRes = true;
}

// ============================================================ WIC 背景图片缓存
static bool EnsureBgCache(int w, int h) {
    if (g_bgPath.empty() || w <= 0 || h <= 0) {
        g_bgScaled.clear(); g_bgCacheW = g_bgCacheH = 0; g_bgCachePath.clear();
        return false;
    }
    if (g_bgCachePath == g_bgPath && g_bgCacheW == w && g_bgCacheH == h && g_bgScaled.size() == (size_t)w * h * 4)
        return true;
    g_bgScaled.clear(); g_bgCacheW = g_bgCacheH = 0; g_bgCachePath = g_bgPath;

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool needUninit = SUCCEEDED(hrInit);
    IWICImagingFactory* fac = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frm = nullptr;
    IWICBitmapClipper* clip = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac)))) {
        if (SUCCEEDED(fac->CreateDecoderFromFilename(g_bgPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &frm))) {
            UINT sw = 0, sh = 0;
            if (SUCCEEDED(frm->GetSize(&sw, &sh)) && sw > 0 && sh > 0) {
                double tr = (double)w / h, sr = (double)sw / sh;
                WICRect rc = { 0, 0, (INT)sw, (INT)sh };
                if (sr > tr) {
                    int cw = std::max(1, (int)std::lround(sh * tr));
                    rc.X = ((int)sw - cw) / 2; rc.Width = cw;
                } else {
                    int ch = std::max(1, (int)std::lround(sw / tr));
                    rc.Y = ((int)sh - ch) / 2; rc.Height = ch;
                }
                if (SUCCEEDED(fac->CreateBitmapClipper(&clip)) &&
                    SUCCEEDED(clip->Initialize(frm, &rc)) &&
                    SUCCEEDED(fac->CreateBitmapScaler(&scaler)) &&
                    SUCCEEDED(scaler->Initialize(clip, (UINT)w, (UINT)h, WICBitmapInterpolationModeFant)) &&
                    SUCCEEDED(fac->CreateFormatConverter(&conv)) &&
                    SUCCEEDED(conv->Initialize(scaler, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                    g_bgScaled.resize((size_t)w * h * 4);
                    if (SUCCEEDED(conv->CopyPixels(nullptr, (UINT)w * 4, (UINT)g_bgScaled.size(), g_bgScaled.data()))) {
                        g_bgCacheW = w; g_bgCacheH = h; ok = true;
                    } else {
                        g_bgScaled.clear();
                    }
                }
            }
        }
    }
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (clip) clip->Release();
    if (frm) frm->Release();
    if (dec) dec->Release();
    if (fac) fac->Release();
    if (needUninit) CoUninitialize();
    return ok;
}

// ============================================================ 绘制（双底色 Alpha 恢复 + 圆角抗锯齿）
static void MakeFonts() {
    if (g_fTitle) { DeleteObject(g_fTitle); DeleteObject(g_fText); DeleteObject(g_fSmall); DeleteObject(g_fPct); }
    auto mk = [](int px, int w) {
        // 使用 ANTIALIASED_QUALITY 避免半透明背景上出现 ClearType 彩边
        return CreateFontW(-S(px), 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    };
    g_fTitle = mk(13, FW_SEMIBOLD); g_fText = mk(12, FW_NORMAL); g_fSmall = mk(11, FW_NORMAL); g_fPct = mk(13, FW_BOLD);
}

static void Txt(HDC dc, HFONT f, COLORREF c, const std::wstring& s, int l, int t, int r, int b, UINT fmt) {
    SelectObject(dc, f); SetTextColor(dc, c);
    RECT rc{ l, t, r, b };
    DrawTextW(dc, s.c_str(), (int)s.size(), &rc, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}
static void FillRound(HDC dc, int l, int t, int r, int b, int rad, COLORREF c) {
    HBRUSH br = CreateSolidBrush(c);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, l, t, r + 1, b + 1, rad, rad);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(br);
}

static void DrawChevron(HDC dc, int cx, int cy, int half, bool pointDown, COLORREF c) {
    POINT pts[3];
    if (pointDown) {
        pts[0] = { cx - half, cy - half / 2 };
        pts[1] = { cx + half, cy - half / 2 };
        pts[2] = { cx, cy + (half + 1) / 2 + 1 };
    } else {
        pts[0] = { cx - half, cy + (half + 1) / 2 };
        pts[1] = { cx + half, cy + (half + 1) / 2 };
        pts[2] = { cx, cy - half / 2 - 1 };
    }
    HBRUSH br = CreateSolidBrush(c);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, pts, 3);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(br);
}

static std::wstring ShortWinTag(const Item& it) {
    const std::wstring& l = it.label;
    if (l.find(L"5小时") != std::wstring::npos) return L"5h";
    if (l.find(L"每周") != std::wstring::npos) return Tr(L"周", L"W");
    if (l.find(L"永久") != std::wstring::npos) return Tr(L"永", L"P");
    if (l.find(L"每日") != std::wstring::npos) return Tr(L"日", L"D");
    if (l.find(L"额外") != std::wstring::npos) return Tr(L"额", L"E");
    if (l.find(L"余额") != std::wstring::npos) return L"";
    return Pick(it.label, it.labelEn);
}

static int WidgetWidthPx() {
    return g_compact ? S(std::min(g_width, 226)) : S(g_width);
}

static int LayoutCompact(HDC dc, bool draw, int W) {
    const int padX = S(10), padY = S(7), rowH = S(18), barH = S(2), rowGap = S(5), btnGap = S(16);
    int y = padY;
    time_t now = time(nullptr);
    if (draw) SetBkMode(dc, TRANSPARENT);
    const Theme& th = T();
    const int dataRight = W - padX - btnGap;
    const int lblW = S(56);
    const int dataLeft = padX + S(7) + lblW;

    g_toggleRc = { W - S(22), padY, W - S(2), padY + rowH };

    struct CompactRow {
        COLORREF accent;
        std::wstring name;
        std::vector<const Item*> items;
        std::wstring msg;
    };
    std::vector<CompactRow> rows;

    for (const auto& s : g_src) {
        if (!s.enabled) continue;
        if (!s.hasRes || !s.res.ok) {
            CompactRow cr; cr.accent = s.accent;
            cr.name = (s.key == L"Muse") ? L"Muse" : (s.key == L"Antigravity" ? L"AGY" : s.title);
            cr.msg = (s.busy && !s.hasRes) ? Tr(L"加载中…", L"Loading…")
                   : (s.hasRes ? Pick(s.res.status, s.res.statusEn) : Tr(L"等待…", L"Wait…"));
            rows.push_back(std::move(cr));
            continue;
        }
        if (s.key == L"Antigravity" && s.res.items.size() > 2) {
            std::vector<const Item*> gem, cla, oth;
            for (const auto& it : s.res.items) {
                if (it.label.find(L"Gemini") == 0) gem.push_back(&it);
                else if (it.label.find(L"Claude") == 0) cla.push_back(&it);
                else oth.push_back(&it);
            }
            if (!gem.empty()) rows.push_back({ s.accent, L"Gemini", gem, L"" });
            if (!cla.empty()) rows.push_back({ s.accent, L"Claude", cla, L"" });
            if (!oth.empty()) rows.push_back({ s.accent, L"AGY", oth, L"" });
        } else {
            CompactRow cr; cr.accent = s.accent;
            cr.name = (s.key == L"Muse") ? L"Muse" : s.title;
            for (const auto& it : s.res.items) cr.items.push_back(&it);
            rows.push_back(std::move(cr));
        }
    }

    for (size_t ri = 0; ri < rows.size(); ++ri) {
        const auto& cr = rows[ri];
        if (ri > 0) y += rowGap;
        if (draw) {
            FillRound(dc, padX, y + S(4), padX + S(3), y + rowH - S(4), S(2), cr.accent);
            Txt(dc, g_fTitle, th.text, cr.name, padX + S(7), y, dataLeft, y + rowH, DT_LEFT);
            if (!cr.items.empty()) {
                int n = (int)cr.items.size();
                if (n == 1) {
                    const Item& it = *cr.items[0];
                    double rem = (it.reset && it.reset <= now) ? 100.0 : it.remain;
                    std::wstring valStr = it.valueText;
                    if (valStr.empty()) { wchar_t p[16]; swprintf_s(p, L"%.0f%%", rem); valStr = p; }
                    COLORREF vc = LevelColor(rem);
                    Txt(dc, g_fPct, vc, valStr, dataLeft, y, dataRight, y + rowH, DT_RIGHT);
                    if (it.showBar) {
                        int by = y + rowH;
                        FillRound(dc, dataLeft, by, dataRight, by + barH, barH, th.track);
                        int fw = (int)std::lround((dataRight - dataLeft) * rem / 100.0);
                        if (rem > 0) fw = std::max(fw, barH);
                        if (fw > 0) FillRound(dc, dataLeft, by, dataLeft + fw, by + barH, barH, vc);
                    }
                } else {
                    int cols = std::min(n, 2);
                    int gap = S(8);
                    int colW = (dataRight - dataLeft - gap * (cols - 1)) / cols;
                    for (int c = 0; c < cols; ++c) {
                        const Item& it = *cr.items[c];
                        int cl = dataLeft + c * (colW + gap);
                        int crX = (c == cols - 1) ? dataRight : (cl + colW);
                        double rem = (it.reset && it.reset <= now) ? 100.0 : it.remain;
                        std::wstring valStr = it.valueText;
                        if (valStr.empty()) { wchar_t p[16]; swprintf_s(p, L"%.0f%%", rem); valStr = p; }
                        std::wstring tag = ShortWinTag(it);
                        COLORREF vc = LevelColor(rem);
                        if (!tag.empty()) Txt(dc, g_fSmall, th.dim, tag, cl, y, crX - S(30), y + rowH, DT_LEFT);
                        Txt(dc, g_fPct, vc, valStr, cl, y, crX, y + rowH, DT_RIGHT);
                        int by = y + rowH;
                        FillRound(dc, cl, by, crX, by + barH, barH, th.track);
                        int fw = (int)std::lround((crX - cl) * rem / 100.0);
                        if (rem > 0) fw = std::max(fw, barH);
                        if (fw > 0) FillRound(dc, cl, by, cl + fw, by + barH, barH, vc);
                    }
                }
            } else {
                Txt(dc, g_fSmall, th.dim, cr.msg, dataLeft, y, dataRight, y + rowH, DT_RIGHT);
            }
        }
        y += rowH + barH;
    }

    if (draw) {
        int cx = (g_toggleRc.left + g_toggleRc.right) / 2;
        int cy = (g_toggleRc.top + g_toggleRc.bottom) / 2;
        DrawChevron(dc, cx, cy, S(4), false, g_btnHover ? th.text : th.dim);
    }
    return y + padY;
}

static int Layout(HDC dc, bool draw, int W) {
    if (g_compact) return LayoutCompact(dc, draw, W);
    const int pad = S(12), hdrH = S(22), rowH = S(18), barH = S(6), rowGap = S(8), secGap = S(10), btnGap = S(16);
    int y = pad; bool first = true;
    time_t now = time(nullptr);
    if (draw) SetBkMode(dc, TRANSPARENT);
    const Theme& th = T();
    g_toggleRc = { W - S(24), pad, W - S(4), pad + hdrH };
    for (auto& s : g_src) {
        if (!s.enabled) continue;
        int rightPad = first ? btnGap : 0;
        if (!first) {
            if (draw) { RECT ln{ pad, y + secGap / 2, W - pad, y + secGap / 2 + 1 }; HBRUSH b = CreateSolidBrush(th.line); FillRect(dc, &ln, b); DeleteObject(b); }
            y += secGap;
        }
        first = false;
        // 标题行
        if (draw) {
            FillRound(dc, pad, y + S(6), pad + S(3), y + hdrH - S(6), S(3), s.accent);
            Txt(dc, g_fTitle, th.text, s.title, pad + S(9), y, W - pad - S(110) - rightPad, y + hdrH, DT_LEFT);
            std::wstring st;
            if (s.busy && !s.hasRes) st = Tr(L"加载中…", L"Loading…");
            else if (s.hasRes && s.res.ok) {
                const std::wstring& ex = Pick(s.res.extra, s.res.extraEn);
                st = ex.empty() ? L"" : ex + L" · ";
                st += s.res.dataTime ? FmtAgo(s.res.dataTime) : L"";
                if (s.busy) st = std::wstring(Tr(L"刷新中… ", L"Refreshing… ")) + st;
            }
            Txt(dc, g_fSmall, th.dim, st, W - pad - S(140) - rightPad, y, W - pad - rightPad, y + hdrH, DT_RIGHT);
        }
        y += hdrH;
        if (s.hasRes && s.res.ok) {
            for (auto& it : s.res.items) {
                double rem = it.remain;
                std::wstring rs = Pick(it.subText, it.subTextEn);
                if (rs.empty() && it.reset) {
                    if (it.reset <= now) { rem = 100; rs = Tr(L"已重置", L"reset"); }
                    else rs = L"↻ " + FmtLeft(it.reset - now);
                }
                std::wstring valStr = it.valueText;
                if (valStr.empty()) { wchar_t pct[16]; swprintf_s(pct, L"%.0f%%", rem); valStr = pct; }
                COLORREF valCol = LevelColor(rem);
                if (draw) {
                    const std::wstring& lbl = Pick(it.label, it.labelEn);
                    SIZE rsz = { 0, 0 }, vsz = { 0, 0 };
                    SelectObject(dc, g_fSmall);
                    GetTextExtentPoint32W(dc, rs.c_str(), (int)rs.size(), &rsz);
                    SelectObject(dc, g_fPct);
                    GetTextExtentPoint32W(dc, valStr.c_str(), (int)valStr.size(), &vsz);
                    int valW = std::max(S(46), (int)vsz.cx + S(2));
                    int rsRight = W - pad - valW - S(6);
                    int lblRight = rs.empty() ? rsRight : (rsRight - rsz.cx - S(6));
                    Txt(dc, g_fText, th.text, lbl, pad, y, lblRight, y + rowH, DT_LEFT);
                    if (!rs.empty()) Txt(dc, g_fSmall, th.dim, rs, lblRight, y, rsRight, y + rowH, DT_RIGHT);
                    Txt(dc, g_fPct, valCol, valStr, W - pad - valW, y, W - pad, y + rowH, DT_RIGHT);
                }
                y += rowH + S(3);
                if (it.showBar) {
                    if (draw) {
                        FillRound(dc, pad, y, W - pad, y + barH, barH, th.track);
                        int fw = (int)std::lround((W - 2 * pad) * rem / 100.0);
                        if (rem > 0) fw = std::max(fw, barH);
                        if (fw > 0) FillRound(dc, pad, y, pad + fw, y + barH, barH, valCol);
                    }
                    y += barH + rowGap;
                } else {
                    y += S(2);
                }
            }
            const std::wstring& stMsg = Pick(s.res.status, s.res.statusEn);
            if (!stMsg.empty()) {
                if (draw) Txt(dc, g_fSmall, th.warn, stMsg, pad, y, W - pad, y + rowH, DT_LEFT);
                y += rowH;
            }
            y -= rowGap / 2;
        } else {
            const std::wstring& stMsg = Pick(s.res.status, s.res.statusEn);
            std::wstring msg = s.hasRes ? stMsg : Tr(L"等待数据…", L"Waiting…");
            if (draw) Txt(dc, g_fSmall, th.dim, msg, pad, y, W - pad, y + rowH, DT_LEFT);
            y += rowH;
        }
    }
    if (draw) {
        int cx = (g_toggleRc.left + g_toggleRc.right) / 2;
        int cy = (g_toggleRc.top + g_toggleRc.bottom) / 2;
        DrawChevron(dc, cx, cy, S(4), true, g_btnHover ? th.text : th.dim);
    }
    return y + pad;
}

static void ComposeFrame(HDC scr, int w, int h, BYTE* outBits) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;

    void *bBits = nullptr, *wBits = nullptr;
    HDC dcB = CreateCompatibleDC(scr), dcW = CreateCompatibleDC(scr);
    HBITMAP bmpB = CreateDIBSection(dcB, &bi, DIB_RGB_COLORS, &bBits, nullptr, 0);
    HBITMAP bmpW = CreateDIBSection(dcW, &bi, DIB_RGB_COLORS, &wBits, nullptr, 0);
    HGDIOBJ oldB = SelectObject(dcB, bmpB), oldW = SelectObject(dcW, bmpW);

    memset(bBits, 0x00, (size_t)w * h * 4);
    memset(wBits, 0xFF, (size_t)w * h * 4);
    Layout(dcB, true, w);
    Layout(dcW, true, w);
    GdiFlush();

    bool hasImg = EnsureBgCache(w, h);
    COLORREF bgC = T().bg;
    int defB = GetBValue(bgC), defG = GetGValue(bgC), defR = GetRValue(bgC);
    int bgA = (g_bgAlpha <= 0) ? 1 : g_bgAlpha; // 保留最小 Alpha=1 以便 0% 时仍可点击拖动/右键
    double rad = (double)S(10);

    const BYTE* pB = (const BYTE*)bBits;
    const BYTE* pW = (const BYTE*)wBits;
    for (int y = 0; y < h; ++y) {
        double dy = 0.0;
        if (y < rad) dy = rad - (y + 0.5);
        else if (y >= h - rad) dy = (y + 0.5) - (h - rad);
        for (int x = 0; x < w; ++x) {
            size_t idx = ((size_t)y * w + x) * 4;
            double mask = 1.0;
            if (dy > 0.0) {
                double dx = 0.0;
                if (x < rad) dx = rad - (x + 0.5);
                else if (x >= w - rad) dx = (x + 0.5) - (w - rad);
                if (dx > 0.0) {
                    double dist = std::sqrt(dx * dx + dy * dy);
                    mask = std::min(1.0, std::max(0.0, rad + 0.5 - dist));
                }
            }

            // 背景像素（预乘）
            int sb = defB, sg = defG, sr = defR, sa = 255;
            if (hasImg) {
                sb = g_bgScaled[idx]; sg = g_bgScaled[idx + 1]; sr = g_bgScaled[idx + 2]; sa = g_bgScaled[idx + 3];
            }
            int ba = (int)std::lround((bgA * sa / 255.0) * mask);
            int pb = (sb * ba + 127) / 255;
            int pg = (sg * ba + 127) / 255;
            int pr = (sr * ba + 127) / 255;

            // 前景像素（双底色 Alpha 恢复，已预乘）
            int b0 = pB[idx], g0 = pB[idx + 1], r0 = pB[idx + 2];
            int db = std::min(255, std::max(0, (int)pW[idx] - b0));
            int dg = std::min(255, std::max(0, (int)pW[idx + 1] - g0));
            int dr = std::min(255, std::max(0, (int)pW[idx + 2] - r0));
            int fa = 255 - std::max(dr, std::max(dg, db));
            int fb = std::min(b0, fa), fg = std::min(g0, fa), fr = std::min(r0, fa);

            // 若前景落在圆角外，按 mask 裁剪
            if (mask < 1.0) {
                fa = (int)std::lround(fa * mask);
                fb = (int)std::lround(fb * mask);
                fg = (int)std::lround(fg * mask);
                fr = (int)std::lround(fr * mask);
            }

            // Porter-Duff: fg OVER bg
            int inv = 255 - fa;
            outBits[idx]     = (BYTE)std::min(255, fb + (pb * inv + 127) / 255);
            outBits[idx + 1] = (BYTE)std::min(255, fg + (pg * inv + 127) / 255);
            outBits[idx + 2] = (BYTE)std::min(255, fr + (pr * inv + 127) / 255);
            outBits[idx + 3] = (BYTE)std::min(255, fa + (ba * inv + 127) / 255);
        }
    }

    SelectObject(dcB, oldB); DeleteObject(bmpB); DeleteDC(dcB);
    SelectObject(dcW, oldW); DeleteObject(bmpW); DeleteDC(dcW);
}

static void RedrawLayered(bool anchorResize = false) {
    if (!g_hwnd) return;
    HDC scr = GetDC(nullptr);
    int w = WidgetWidthPx();
    HDC tmp = CreateCompatibleDC(scr);
    int h = Layout(tmp, false, w);
    DeleteDC(tmp);

    POINT ptDst;
    POINT* pPtDst = nullptr;
    if (anchorResize) {
        RECT rc; GetWindowRect(g_hwnd, &rc);
        ptDst.x = rc.left; ptDst.y = rc.top;
        HMONITOR mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{ sizeof(mi) };
        if (GetMonitorInfoW(mon, &mi)) {
            int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
            int mx = (mi.rcWork.left + mi.rcWork.right) / 2, my = (mi.rcWork.top + mi.rcWork.bottom) / 2;
            if (cx > mx) ptDst.x = rc.right - w;
            if (cy > my) ptDst.y = rc.bottom - h;
            if (ptDst.x + w > mi.rcWork.right) ptDst.x = mi.rcWork.right - w;
            if (ptDst.x < mi.rcWork.left) ptDst.x = mi.rcWork.left;
            if (ptDst.y + h > mi.rcWork.bottom) ptDst.y = mi.rcWork.bottom - h;
            if (ptDst.y < mi.rcWork.top) ptDst.y = mi.rcWork.top;
        }
        pPtDst = &ptDst;
        IniSetInt(L"General", L"X", ptDst.x);
        IniSetInt(L"General", L"Y", ptDst.y);
    }
    g_curW = w; g_curH = h;

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* outBits = nullptr;
    HDC dcOut = CreateCompatibleDC(scr);
    HBITMAP bmpOut = CreateDIBSection(dcOut, &bi, DIB_RGB_COLORS, &outBits, nullptr, 0);
    HGDIOBJ oldOut = SelectObject(dcOut, bmpOut);

    ComposeFrame(scr, w, h, (BYTE*)outBits);

    POINT ptSrc{ 0, 0 };
    SIZE sz{ w, h };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_hwnd, scr, pPtDst, &sz, dcOut, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(dcOut, oldOut); DeleteObject(bmpOut); DeleteDC(dcOut);
    ReleaseDC(nullptr, scr);
}

static void ToggleCompact() {
    g_compact = !g_compact;
    IniSetInt(L"General", L"Compact", g_compact ? 1 : 0);
    g_bgCachePath.clear();
    RedrawLayered(true);
}

static void Relayout() {
    RedrawLayered();
}

static bool PickBgImage(HWND hw) {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hw;
    ofn.lpstrFilter = g_en
        ? L"Images (*.png;*.jpg;*.jpeg;*.bmp;*.webp)\0*.png;*.jpg;*.jpeg;*.bmp;*.webp\0All Files (*.*)\0*.*\0"
        : L"图片文件 (*.png;*.jpg;*.jpeg;*.bmp;*.webp)\0*.png;*.jpg;*.jpeg;*.bmp;*.webp\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = Tr(L"选择背景图片", L"Choose background image");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    g_bgPath = file;
    WritePrivateProfileStringW(L"General", L"BackgroundImage", g_bgPath.c_str(), g_ini.c_str());
    g_bgCachePath.clear();
    RedrawLayered();
    return true;
}

// ============================================================ 窗口
static void ShowMenu(HWND hw, int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (g_compact ? MF_CHECKED : 0), ID_COMPACT, Tr(L"精简浏览", L"Compact view"));
    AppendMenuW(m, MF_STRING, ID_REFRESH, Tr(L"立即刷新\tDouble-click", L"Refresh now\tDouble-click"));
    HMENU mInt = CreatePopupMenu();
    bool matchedMin = false;
    for (int i = 0; i < REFRESH_MIN_COUNT; ++i) {
        bool chk = (g_cliMin == REFRESH_MINS[i]);
        if (chk) matchedMin = true;
        wchar_t lbl[48];
        if (g_en) swprintf_s(lbl, L"%d min", REFRESH_MINS[i]);
        else swprintf_s(lbl, L"%d 分钟", REFRESH_MINS[i]);
        AppendMenuW(mInt, MF_STRING | (chk ? MF_CHECKED : 0), ID_REFRESH_MIN_BASE + i, lbl);
    }
    if (!matchedMin) {
        wchar_t lbl[48];
        if (g_en) swprintf_s(lbl, L"Current (%d min)", g_cliMin);
        else swprintf_s(lbl, L"当前 (%d 分钟)", g_cliMin);
        AppendMenuW(mInt, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(mInt, MF_STRING | MF_CHECKED | MF_GRAYED, 0, lbl);
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mInt, Tr(L"刷新间隔", L"Refresh interval"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    int enabledCount = 0;
    for (const auto& s : g_src) if (s.enabled) ++enabledCount;
    for (size_t i = 0; i < g_src.size(); ++i) {
        UINT flags = MF_STRING | (g_src[i].enabled ? MF_CHECKED : 0);
        if (g_src[i].enabled && enabledCount <= 1) flags |= MF_GRAYED;
        AppendMenuW(m, flags, ID_SRC_BASE + i, g_src[i].title.c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    HMENU mSort = CreatePopupMenu();
    for (size_t i = 0; i < g_src.size(); ++i) {
        HMENU sub = CreatePopupMenu();
        AppendMenuW(sub, MF_STRING | (i == 0 ? MF_GRAYED : 0), ID_MOVE_UP_BASE + i, Tr(L"↑ 上移", L"↑ Move up"));
        AppendMenuW(sub, MF_STRING | (i + 1 >= g_src.size() ? MF_GRAYED : 0), ID_MOVE_DOWN_BASE + i, Tr(L"↓ 下移", L"↓ Move down"));
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_STRING | (i == 0 ? MF_GRAYED : 0), ID_MOVE_TOP_BASE + i, Tr(L"置顶", L"Move to top"));
        AppendMenuW(sub, MF_STRING | (i + 1 >= g_src.size() ? MF_GRAYED : 0), ID_MOVE_BOTTOM_BASE + i, Tr(L"置底", L"Move to bottom"));
        std::wstring lbl = g_src[i].title + (g_src[i].enabled ? L"" : Tr(L"（已隐藏）", L" (hidden)"));
        AppendMenuW(mSort, MF_POPUP, (UINT_PTR)sub, lbl.c_str());
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mSort, Tr(L"排序", L"Order"));

    HMENU mBg = CreatePopupMenu();
    AppendMenuW(mBg, MF_STRING, ID_BG_PICK, Tr(L"选择背景图片…", L"Choose image…"));
    AppendMenuW(mBg, MF_STRING | (g_bgPath.empty() ? MF_GRAYED : 0), ID_BG_CLEAR, Tr(L"清除背景图片", L"Clear image"));
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mBg, Tr(L"背景图片", L"Background image"));

    HMENU mBgA = CreatePopupMenu();
    bool matched = false;
    int curPct = (int)std::lround(g_bgAlpha * 100.0 / 255.0);
    for (int i = 0; i < BG_ALPHA_COUNT; ++i) {
        int val = (int)std::lround(BG_ALPHA_PCTS[i] * 255.0 / 100.0);
        bool chk = (std::abs(g_bgAlpha - val) <= 1);
        if (chk) matched = true;
        wchar_t lbl[48];
        if (BG_ALPHA_PCTS[i] == 100) wcscpy_s(lbl, Tr(L"100%（不透明）", L"100% (opaque)"));
        else if (BG_ALPHA_PCTS[i] == 0) wcscpy_s(lbl, Tr(L"0%（全透明）", L"0% (transparent)"));
        else swprintf_s(lbl, L"%d%%", BG_ALPHA_PCTS[i]);
        AppendMenuW(mBgA, MF_STRING | (chk ? MF_CHECKED : 0), ID_BG_ALPHA_BASE + i, lbl);
    }
    if (!matched) {
        wchar_t lbl[48]; swprintf_s(lbl, Tr(L"当前 (%d%%)", L"Current (%d%%)"), curPct);
        AppendMenuW(mBgA, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(mBgA, MF_STRING | MF_CHECKED | MF_GRAYED, 0, lbl);
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mBgA, Tr(L"背景不透明度", L"Background opacity"));

    AppendMenuW(m, MF_STRING | (g_light ? MF_CHECKED : 0), ID_LIGHT, Tr(L"浅色主题（白底黑字）", L"Light theme"));

    HMENU mLang = CreatePopupMenu();
    AppendMenuW(mLang, MF_STRING | (!g_en ? MF_CHECKED : 0), ID_LANG_ZH, L"中文");
    AppendMenuW(mLang, MF_STRING | (g_en ? MF_CHECKED : 0), ID_LANG_EN, L"English");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mLang, Tr(L"语言 / Language", L"Language / 语言"));

    AppendMenuW(m, MF_STRING | (g_top ? MF_CHECKED : 0), ID_TOP, Tr(L"窗口置顶", L"Always on top"));
    AppendMenuW(m, MF_STRING | (AutorunEnabled() ? MF_CHECKED : 0), ID_AUTORUN, Tr(L"开机自启", L"Run at startup"));
    AppendMenuW(m, MF_STRING, ID_CONFIG, Tr(L"打开配置文件", L"Open config file"));
    AppendMenuW(m, MF_STRING, ID_FOLDER, Tr(L"打开程序目录（含原始输出）", L"Open program folder"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_EXIT, Tr(L"退出", L"Exit"));
    SetForegroundWindow(hw);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, x, y, 0, hw, nullptr);
    DestroyMenu(m);
}

static void RefreshAll(bool force) {
    for (int i = 0; i < (int)g_src.size(); ++i) {
        if (force) { g_src[i].nextUploadAfter = 0; g_src[i].uploadFailCount = 0; }
        StartFetch(i, force);
    }
    Relayout();
}

static LRESULT CALLBACK WndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hw, &pt);
        if (PtInRect(&g_toggleRc, pt)) return HTCLIENT;
        return HTCAPTION;   // 其他区域整窗可拖动
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSEMOVE: {
        if (!g_btnHover) {
            g_btnHover = true;
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hw, 0 };
            TrackMouseEvent(&tme);
            RedrawLayered();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_btnHover) { g_btnHover = false; RedrawLayered(); }
        return 0;
    case WM_LBUTTONUP: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (PtInRect(&g_toggleRc, pt)) ToggleCompact();
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hw, &pt);
        ShowMenu(hw, pt.x, pt.y);
        return 0;
    }
    case WM_NCLBUTTONDBLCLK: LoadConfig(); RefreshAll(true); return 0;
    case WM_NCRBUTTONUP: ShowMenu(hw, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
    case WM_EXITSIZEMOVE: {
        RECT rc; GetWindowRect(hw, &rc);
        IniSetInt(L"General", L"X", rc.left); IniSetInt(L"General", L"Y", rc.top);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= ID_SRC_BASE && id < ID_SRC_BASE + (int)g_src.size()) {
            int idx = id - ID_SRC_BASE;
            int enabledCount = 0;
            for (const auto& s : g_src) if (s.enabled) ++enabledCount;
            if (!g_src[idx].enabled || enabledCount > 1) {
                g_src[idx].enabled = !g_src[idx].enabled;
                IniSetInt(g_src[idx].key.c_str(), L"Enabled", g_src[idx].enabled ? 1 : 0);
                if (g_src[idx].enabled) StartFetch(idx, false);
                Relayout();
            }
            return 0;
        }
        if (id >= ID_MOVE_UP_BASE && id < ID_MOVE_UP_BASE + (int)g_src.size()) {
            int idx = id - ID_MOVE_UP_BASE;
            if (idx > 0) { std::swap(g_src[idx], g_src[idx - 1]); SaveOrder(); Relayout(); }
            return 0;
        }
        if (id >= ID_MOVE_DOWN_BASE && id < ID_MOVE_DOWN_BASE + (int)g_src.size()) {
            int idx = id - ID_MOVE_DOWN_BASE;
            if (idx + 1 < (int)g_src.size()) { std::swap(g_src[idx], g_src[idx + 1]); SaveOrder(); Relayout(); }
            return 0;
        }
        if (id >= ID_MOVE_TOP_BASE && id < ID_MOVE_TOP_BASE + (int)g_src.size()) {
            int idx = id - ID_MOVE_TOP_BASE;
            if (idx > 0) {
                Source tmp = std::move(g_src[idx]);
                g_src.erase(g_src.begin() + idx);
                g_src.insert(g_src.begin(), std::move(tmp));
                SaveOrder(); Relayout();
            }
            return 0;
        }
        if (id >= ID_MOVE_BOTTOM_BASE && id < ID_MOVE_BOTTOM_BASE + (int)g_src.size()) {
            int idx = id - ID_MOVE_BOTTOM_BASE;
            if (idx + 1 < (int)g_src.size()) {
                Source tmp = std::move(g_src[idx]);
                g_src.erase(g_src.begin() + idx);
                g_src.push_back(std::move(tmp));
                SaveOrder(); Relayout();
            }
            return 0;
        }
        if (id >= ID_REFRESH_MIN_BASE && id < ID_REFRESH_MIN_BASE + REFRESH_MIN_COUNT) {
            g_cliMin = REFRESH_MINS[id - ID_REFRESH_MIN_BASE];
            IniSetInt(L"General", L"CliRefreshMinutes", g_cliMin);
            return 0;
        }
        if (id >= ID_BG_ALPHA_BASE && id < ID_BG_ALPHA_BASE + BG_ALPHA_COUNT) {
            int pct = BG_ALPHA_PCTS[id - ID_BG_ALPHA_BASE];
            g_bgAlpha = (int)std::lround(pct * 255.0 / 100.0);
            IniSetInt(L"General", L"BgOpacity", g_bgAlpha);
            RedrawLayered();
            return 0;
        }
        switch (id) {
        case ID_REFRESH: LoadConfig(); g_bgCachePath.clear(); RefreshAll(true); break;
        case ID_COMPACT: ToggleCompact(); break;
        case ID_LIGHT:
            g_light = !g_light;
            IniSetInt(L"General", L"LightTheme", g_light ? 1 : 0);
            RedrawLayered();
            break;
        case ID_BG_PICK: PickBgImage(hw); break;
        case ID_BG_CLEAR:
            g_bgPath.clear(); g_bgCachePath.clear(); g_bgScaled.clear();
            WritePrivateProfileStringW(L"General", L"BackgroundImage", L"", g_ini.c_str());
            RedrawLayered();
            break;
        case ID_LANG_ZH:
            g_en = false;
            WritePrivateProfileStringW(L"General", L"Language", L"zh", g_ini.c_str());
            SetWindowTextW(hw, L"额度监控");
            RedrawLayered();
            break;
        case ID_LANG_EN:
            g_en = true;
            WritePrivateProfileStringW(L"General", L"Language", L"en", g_ini.c_str());
            SetWindowTextW(hw, L"Usage Monitor");
            RedrawLayered();
            break;
        case ID_TOP:
            g_top = !g_top; IniSetInt(L"General", L"TopMost", g_top);
            SetWindowPos(hw, g_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            break;
        case ID_AUTORUN: SetAutorun(!AutorunEnabled()); break;
        case ID_CONFIG: ShellExecuteW(hw, L"open", L"notepad.exe", (L"\"" + g_ini + L"\"").c_str(), nullptr, SW_SHOWNORMAL); break;
        case ID_FOLDER: ShellExecuteW(hw, L"open", g_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case ID_EXIT: DestroyWindow(hw); break;
        }
        return 0;
    }
    case WM_TIMER: {
        ULONGLONG now = GetTickCount64();
        for (int i = 0; i < (int)g_src.size(); ++i) {
            Source& s = g_src[i];
            if (!s.hasRes || now - s.lastStart >= (ULONGLONG)g_cliMin * 60000ULL) StartFetch(i, false);
            else if (s.hasRes && s.res.ok && !s.uploading && now >= s.nextUploadAfter) MaybeStartUpload(s, false);
        }
        RedrawLayered();                     // 更新倒计时
        return 0;
    }
    case WM_APP_RESULT: {
        std::unique_ptr<FetchMsg> msg((FetchMsg*)lp);
        for (auto& s : g_src) {
            if (s.key == msg->key) {
                s.busy = false;
                bool fetchOk = msg->res.ok;
                ApplyResult(s, std::move(msg->res));
                if (fetchOk) MaybeStartUpload(s, false);
                break;
            }
        }
        Relayout();
        return 0;
    }
    case WM_APP_UPLOAD_DONE: {
        std::unique_ptr<UploadDoneMsg> msg((UploadDoneMsg*)lp);
        ULONGLONG now = GetTickCount64();
        for (auto& s : g_src) {
            if (s.key == msg->key) {
                s.uploading = false;
                if (msg->ok) {
                    s.uploadFailCount = 0;
                    s.lastUploadOk = now;
                    s.nextUploadAfter = now + (ULONGLONG)g_relayUploadMin * 60000ULL;
                } else {
                    s.uploadFailCount = std::min(s.uploadFailCount + 1, 5);
                    ULONGLONG backoff = std::min<ULONGLONG>(30ULL * 60000ULL, 60000ULL << (s.uploadFailCount - 1));
                    s.nextUploadAfter = now + backoff;
                }
                break;
            }
        }
        return 0;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp); MakeFonts();
        RECT* rc = (RECT*)lp;
        SetWindowPos(hw, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Relayout();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(hw, &ps); EndPaint(hw, &ps);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

// 降低后台功耗：Windows 11 效率模式（EcoQoS）
static void EnableEcoQoS() {
    PROCESS_POWER_THROTTLING_STATE st = {};
    st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    st.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof(st));
}

// 测试用：--render out.bmp [--upload]  同步获取一次数据并输出截图
static int RenderSnapshot(const wchar_t* path, bool doUpload) {
    for (int i = 0; i < (int)g_src.size(); ++i) {
        if (!g_src[i].enabled) continue;
        if (g_src[i].kind == KIND_CLI) RefreshPath();
        Result r = DoFetch(MakeTask(i, true));
        bool ok = r.ok;
        ApplyResult(g_src[i], std::move(r));
        if (doUpload && ok && g_relayUpload && !g_relayUrl.empty() && !g_relayWriteKey.empty() && !IsUploadExcluded(g_src[i].key)) {
            std::string slug = SourceSlug(g_src[i].key);
            std::string body = SerializeUnifiedJson(slug, g_src[i].res);
            DWORD st = 0;
            UploadToRelay(g_relayUrl, g_relayWriteKey, slug, body, st);
        }
    }
    g_dpi = 144; MakeFonts();
    HDC scr = GetDC(nullptr);
    HDC tmp = CreateCompatibleDC(scr);
    int w = WidgetWidthPx(), h = Layout(tmp, false, w);
    DeleteDC(tmp);
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr; HBITMAP bmp = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<BYTE> topDown((size_t)w * h * 4);
    ComposeFrame(scr, w, h, topDown.data());
    // 按棋盘格背景预览半透明效果，并转为 bottom-up BMP 输出
    BYTE* dst = (BYTE*)bits;
    for (int y = 0; y < h; ++y) {
        int sy = h - 1 - y;
        for (int x = 0; x < w; ++x) {
            size_t si = ((size_t)sy * w + x) * 4;
            size_t di = ((size_t)y * w + x) * 4;
            int checker = (((x / 12) + (sy / 12)) & 1) ? 200 : 236;
            int a = topDown[si + 3];
            int inv = 255 - a;
            dst[di]     = (BYTE)std::min(255, topDown[si]     + (checker * inv + 127) / 255);
            dst[di + 1] = (BYTE)std::min(255, topDown[si + 1] + (checker * inv + 127) / 255);
            dst[di + 2] = (BYTE)std::min(255, topDown[si + 2] + (checker * inv + 127) / 255);
            dst[di + 3] = 255;
        }
    }
    GdiFlush();
    BITMAPFILEHEADER fh = {}; DWORD sz = (DWORD)w * h * 4;
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader); fh.bfSize = fh.bfOffBits + sz;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wr; WriteFile(f, &fh, sizeof(fh), &wr, nullptr); WriteFile(f, &bi.bmiHeader, sizeof(bi.bmiHeader), &wr, nullptr); WriteFile(f, bits, sz, &wr, nullptr);
    CloseHandle(f);
    DeleteObject(bmp);
    ReleaseDC(nullptr, scr);
    return 0;
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR cmdLine, int) {
    ImmDisableIME((DWORD)-1);
    ImmDisableTextFrameService((DWORD)-1);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir = exe; g_dir = g_dir.substr(0, g_dir.find_last_of(L'\\'));
    g_ini = g_dir + L"\\UsageWidget.ini";
    LoadConfig();

    int argc; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 3 && !wcscmp(argv[1], L"--render")) {
        bool doUpload = false;
        for (int i = 3; i < argc; ++i) {
            if (!wcscmp(argv[i], L"--light")) g_light = true;
            else if (!wcscmp(argv[i], L"--dark")) g_light = false;
            else if (!wcscmp(argv[i], L"--en")) g_en = true;
            else if (!wcscmp(argv[i], L"--compact")) g_compact = true;
            else if (!wcscmp(argv[i], L"--upload")) doUpload = true;
            else if (!wcscmp(argv[i], L"--bgalpha") && i + 1 < argc) g_bgAlpha = std::min(255, std::max(0, _wtoi(argv[++i])));
            else if (!wcscmp(argv[i], L"--bg") && i + 1 < argc) g_bgPath = argv[++i];
        }
        return RenderSnapshot(argv[2], doUpload);
    }

    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\UsageWidget_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    EnableEcoQoS();

    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS; wc.lpfnWndProc = WndProc; wc.hInstance = hi;
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.lpszClassName = L"UsageWidgetWnd";
    RegisterClassW(&wc);

    int x = IniInt(L"General", L"X", -1), y = IniInt(L"General", L"Y", -1);
    POINT pt{ x, y };
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONULL);
    if (x == -1 || !mon) {
        RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        UINT d = GetDpiForSystem();
        x = wa.right - MulDiv(g_width + 24, d, 96); y = wa.top + MulDiv(24, d, 96);
    }
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | (g_top ? WS_EX_TOPMOST : 0),
        wc.lpszClassName, Tr(L"额度监控", L"Usage Monitor"), WS_POPUP, x, y, 280, 120, nullptr, nullptr, hi, nullptr);
    g_dpi = GetDpiForWindow(g_hwnd);
    MakeFonts();

    Relayout();
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    RefreshAll(true);
    SetCoalescableTimer(g_hwnd, 1, 30000, nullptr, 5000);   // 30 s，允许 5 s 合并以减少唤醒

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    ReleaseMutex(mtx);
    return 0;
}
