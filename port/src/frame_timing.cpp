#include "frame_timing.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

namespace frame_timing {
namespace {

bool g_on = false;

// One sample a game frame: its parts added up over the pictures shown until the next frame
// (at 144 Hz a frame gets two presents and two swaps), and the time to the next frame's start.
constexpr int kColumns = kCpuParts + 4;     // the CPU parts, their sum, GPU, idle, frame interval
constexpr int kWork = kCpuParts, kGpu = kCpuParts + 1, kIdle = kCpuParts + 2, kInterval = kCpuParts + 3;
double g_now[kColumns] = {};
std::vector<double> g_samples[kColumns];
uint64_t g_frame_start = 0, g_report_start = 0;
bool g_gpu_seen = false;

// GL timer queries: a few in flight, each read when its result is there (no waiting).
constexpr GLenum kTimeElapsed = 0x88BF;     // GL_TIME_ELAPSED (_EXT on GLES)
constexpr GLenum kResult = 0x8866, kAvailable = 0x8867;
using GenQueries = void(APIENTRY*)(GLsizei, GLuint*);
using QueryCall = void(APIENTRY*)(GLenum, GLuint);
using EndQuery = void(APIENTRY*)(GLenum);
using GetQueryObject = void(APIENTRY*)(GLuint, GLenum, GLuint*);
using GetError = GLenum(APIENTRY*)();
using GetString = const GLubyte*(APIENTRY*)(GLenum);
GenQueries gen_queries = nullptr;
QueryCall begin_query = nullptr;
EndQuery end_query = nullptr;
GetQueryObject get_query = nullptr;
GetError get_error = nullptr;
int g_gpu_state = 0;                        // 0 not tried, 1 working, -1 none
constexpr int kQueries = 6;
GLuint g_queries[kQueries];
bool g_pending[kQueries] = {};
int g_next = 0, g_open = -1;

uint64_t now() { return SDL_GetTicksNS(); }

bool gpu_ready()
{
    if (g_gpu_state)
        return g_gpu_state > 0;
    g_gpu_state = -1;
#ifdef __ANDROID__
    // GLES: timer queries are GL_EXT_disjoint_timer_query's.
    auto get_string = reinterpret_cast<GetString>(SDL_GL_GetProcAddress("glGetString"));
    const char* ext = get_string ? reinterpret_cast<const char*>(get_string(GL_EXTENSIONS)) : nullptr;
    if (!ext || !std::strstr(ext, "GL_EXT_disjoint_timer_query")) {
        std::fprintf(stderr, "frame time: no GPU timer queries here\n");
        return false;
    }
    gen_queries = reinterpret_cast<GenQueries>(SDL_GL_GetProcAddress("glGenQueriesEXT"));
    begin_query = reinterpret_cast<QueryCall>(SDL_GL_GetProcAddress("glBeginQueryEXT"));
    end_query = reinterpret_cast<EndQuery>(SDL_GL_GetProcAddress("glEndQueryEXT"));
    get_query = reinterpret_cast<GetQueryObject>(SDL_GL_GetProcAddress("glGetQueryObjectuivEXT"));
#else
    gen_queries = reinterpret_cast<GenQueries>(SDL_GL_GetProcAddress("glGenQueries"));
    begin_query = reinterpret_cast<QueryCall>(SDL_GL_GetProcAddress("glBeginQuery"));
    end_query = reinterpret_cast<EndQuery>(SDL_GL_GetProcAddress("glEndQuery"));
    get_query = reinterpret_cast<GetQueryObject>(SDL_GL_GetProcAddress("glGetQueryObjectuiv"));
#endif
    get_error = reinterpret_cast<GetError>(SDL_GL_GetProcAddress("glGetError"));
    if (!gen_queries || !begin_query || !end_query || !get_query || !get_error)
        return false;
    while (get_error() != GL_NO_ERROR) {}
    gen_queries(kQueries, g_queries);
    if (get_error() != GL_NO_ERROR)
        return false;
    g_gpu_state = 1;
    return true;
}

void read_gpu()
{
    for (int i = 0; i < kQueries; i++) {
        if (!g_pending[i] || i == g_open)
            continue;
        GLuint available = 0;
        get_query(g_queries[i], kAvailable, &available);
        if (!available)
            continue;
        GLuint ns = 0;
        get_query(g_queries[i], kResult, &ns);
        g_pending[i] = false;
        g_now[kGpu] += ns / 1e6;
        g_gpu_seen = true;
    }
}

void report()
{
    static const char* kNames[kColumns] = {"emulate", "lines", "smooth", "lights", "sound", "gpu renderer", "present",
                                           "swap", "CPU work", "GPU", "idle", "frame"};
    const size_t n = g_samples[kInterval].size();
    if (!n)
        return;
    std::fprintf(stderr, "frame time over %zu frames (ms: mean / 99%% / longest):", n);
    for (int c = 0; c < kColumns; c++) {
        if (c == kGpu && !g_gpu_seen)
            continue;
        std::vector<double>& v = g_samples[c];
        if (v.empty())
            continue;
        double sum = 0;
        for (double x : v)
            sum += x;
        std::sort(v.begin(), v.end());
        const double p99 = v[std::min(v.size() - 1, (size_t)(v.size() * 0.99))];
        std::fprintf(stderr, " %s %.2f/%.2f/%.2f;", kNames[c], sum / v.size(), p99, v.back());
        v.clear();
    }
    std::fprintf(stderr, "\n");
}

}  // namespace

void set_enabled(bool on) { g_on = on; }
bool enabled() { return g_on; }

Scope::Scope(Part p) : part(p), start(g_on ? now() : 0) {}
void Scope::stop()
{
    if (g_on && start)
        add(part, now() - start);
    start = 0;
}

void add(Part p, uint64_t ns)
{
    if (!g_on)
        return;
    const double ms = ns / 1e6;
    g_now[p] += ms;
    if (p == Lines || p == Smooth || p == Lights)   // (inside the emulated frame's time)
        g_now[Emulate] -= ms;
    if (p == GpuRenderer)                   // (inside the present's)
        g_now[Present] -= ms;
}

void gpu_begin()
{
    if (!g_on || !gpu_ready() || g_pending[g_next])
        return;
    begin_query(kTimeElapsed, g_queries[g_next]);
    g_open = g_next;
}

void gpu_end()
{
    if (!g_on || g_open < 0)
        return;
    end_query(kTimeElapsed);
    g_pending[g_open] = true;
    g_open = -1;
    g_next = (g_next + 1) % kQueries;
}

void frame_done()
{
    if (!g_on)
        return;
    if (g_gpu_state > 0)
        read_gpu();
    const uint64_t t = now();
    if (g_frame_start) {
        double work = 0;
        for (int p = 0; p < kCpuParts; p++)
            if (p != Swap)
                work += g_now[p];
        g_now[kWork] = work;
        g_now[kInterval] = (t - g_frame_start) / 1e6;
        g_now[kIdle] = g_now[kInterval] - work; // (time to spare: in the swap or the pacer's waits)
        for (int c = 0; c < kColumns; c++)
            g_samples[c].push_back(g_now[c]);
    }
    std::fill(g_now, g_now + kColumns, 0.0);
    g_frame_start = t;
    if (!g_report_start)
        g_report_start = t;
    if (t - g_report_start >= 5000000000ull) {
        report();
        g_report_start = t;
    }
}

}  // namespace frame_timing
