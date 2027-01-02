// setup_data.cpp — see setup_data.h.
#include "setup_data.h"
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace cv4engine {
namespace {
std::mutex g_mu;
std::string g_data; bool g_haveData = false;
std::vector<std::string> g_infos;

std::vector<std::string> split(const std::string& s, char sep)
{
    std::vector<std::string> out; size_t p = 0;
    for (;;) {
        const size_t e = s.find(sep, p);
        out.push_back(s.substr(p, e == std::string::npos ? e : e - p));
        if (e == std::string::npos) return out;
        p = e + 1;
    }
}
} // namespace

int SetupRow::num(size_t i, int otherwise) const { return i < extra.size() && !extra[i].empty() ? atoi(extra[i].c_str()) : otherwise; }

void setupIngestData(const void* text, uint32_t len)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_data.assign((const char*)text, len); g_haveData = true;
}
void setupIngestMapScript(const void* text, uint32_t len)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_infos.push_back(std::string((const char*)text, len));
}

const Setup& setup()
{
    static Setup s;
    std::string data; bool have; std::vector<std::string> infos;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        have = g_haveData; g_haveData = false; data.swap(g_data); infos.swap(g_infos);
    }
    if (have) {
        s.sections.clear(); s.scripts.clear();
        SetupRows* rows = nullptr;
        for (const std::string& l : split(data, '\n')) {
            const std::vector<std::string> f = split(l, '\t');
            if (f[0] == "K" && f.size() > 1) rows = &s.sections[f[1]];
            else if (f[0] == "R" && rows && f.size() > 3) {
                SetupRow r;
                r.index = atoi(f[1].c_str()); r.type = f[2]; r.desc = f[3].empty() ? f[2] : f[3];
                r.extra.assign(f.begin() + 4, f.end());
                rows->push_back(r);
            }
        }
        s.ready = !s.sections.empty(); ++s.serial;
        fprintf(stderr, "[setup] %zu sections\n", s.sections.size());
    }
    for (const std::string& t : infos) {
        MapScript m;
        for (const std::string& l : split(t, '\n')) {
            const std::vector<std::string> f = split(l, '\t');
            if (f[0] == "S" && f.size() > 2) {
                m.stem = f[1]; m.desc = f[2];
                if (f.size() > 7) { m.climate = f[6] != "0"; m.sealevel = f[7] != "0"; }
            } else if (f[0] == "E" && f.size() > 2) { m.stem = f[1]; m.error = f[2]; }
            else if (f[0] == "O" && f.size() > 4) {
                MapOption o; o.index = atoi(f[1].c_str()); o.name = f[2]; o.chosen = atoi(f[4].c_str());
                m.options.push_back(o);
                if (f.size() > 5 && f[5] == "1") m.options.back().name.clear();      /* hidden */
                m.options.back().random = f.size() > 6 && f[6] == "1";
            } else if (f[0] == "V" && f.size() > 3) {
                const int i = atoi(f[1].c_str());
                for (MapOption& o : m.options) if (o.index == i) o.values.push_back(f[3]);
            }
        }
        if (!m.stem.empty()) { s.scripts[m.stem] = m; ++s.serial; }
    }
    return s;
}

const SetupRows& Setup::rows(const std::string& section) const
{
    static const SetupRows none;
    const auto i = sections.find(section);
    return i == sections.end() ? none : i->second;
}
const SetupRow* Setup::row(const std::string& section, int index) const
{
    for (const SetupRow& r : rows(section)) if (r.index == index) return &r;
    return nullptr;
}
int Setup::find(const std::string& section, const std::string& word) const
{
    const SetupRows& r = rows(section);
    for (const SetupRow& x : r) if (x.type.find(word) != std::string::npos) return x.index;
    return r.empty() ? -1 : r[0].index;
}
int Setup::constant(const std::string& name, int otherwise) const
{
    for (const SetupRow& r : rows("CONST")) if (r.type == name) return atoi(r.desc.c_str());
    return otherwise;
}

std::vector<std::string> setupTypes(const char* kind)
{
    std::vector<std::string> out;
    for (const SetupRow& r : setup().rows(kind)) {
        if (r.index < 0 || r.index > 65535) continue;
        if ((size_t)r.index >= out.size()) out.resize(r.index + 1);
        out[r.index] = r.type;
    }
    return out;
}

} // namespace cv4engine
