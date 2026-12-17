// Android frame pacing.
//
// On Android an OpenGL ES swap doesn't wait for the panel's refresh the way it does on a
// desktop: buffers queue up and the swaps return in bursts. Phones also report their panel's
// highest refresh rate while switching between rates by themselves (a OnePlus 9 shows this at
// 60 Hz while reporting 120). Timed by the port's own clock, the pictures then drift against
// the panel, and a game frame is now and then shown twice: a hitch.
//
// Swappy takes its timing from Android's Choreographer (the panel's real refreshes), tells the
// panel the content is 60 a second (so it settles on 60 or 120 Hz), and makes each swap wait
// until the picture has been up for a whole 60th of a second. The main loop then runs one game
// frame per picture (locked, as on a desktop at 60 Hz).

#include "android_pacing.h"

#include <EGL/egl.h>
#include <dlfcn.h>
#include <sched.h>
#include <algorithm>
#include <cstdio>
#include <jni.h>
#include <time.h>
#include <unistd.h>
#include <swappy/swappyGL.h>
#include <swappy/swappyGL_extra.h>

namespace {

bool g_active = false;

// The performance hint session, its functions looked up at run time (libandroid has them from
// API 33; the app runs from API 24).
struct HintManager;
struct HintSession;
using GetManager = HintManager* (*)();
using CreateSession = HintSession* (*)(HintManager*, const int32_t*, size_t, int64_t);
using ReportActual = int (*)(HintSession*, int64_t);
ReportActual g_report = nullptr;
HintSession* g_session = nullptr;
double g_hint_target_ms = 1000.0 / 60.0;
int64_t g_work_start = 0;

int64_t now_ns()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

void start_hints()
{
    if (g_hint_target_ms <= 0)
        return;
    void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    auto get = lib ? (GetManager)dlsym(lib, "APerformanceHint_getManager") : nullptr;
    auto create = lib ? (CreateSession)dlsym(lib, "APerformanceHint_createSession") : nullptr;
    g_report = lib ? (ReportActual)dlsym(lib, "APerformanceHint_reportActualWorkDuration") : nullptr;
    HintManager* manager = get ? get() : nullptr;
    const int32_t thread = gettid();
    const int64_t target = (int64_t)(g_hint_target_ms * 1e6);
    g_session = manager && create && g_report ? create(manager, &thread, 1, target) : nullptr;
    if (g_session)
        SDL_Log("Performance hints: on, %.1f ms a frame", g_hint_target_ms);
    else
        SDL_Log("Performance hints: not available on this device (library %d, functions %d %d %d, manager %d)",
                lib != nullptr, get != nullptr, create != nullptr, g_report != nullptr, manager != nullptr);
}

bool g_fast_core = true;
// The cores with the highest top clock (a phone's prime core), and those with the two highest
// (the big cores): Qualcomm's core control parks the prime core while it judges it unneeded,
// and an app can't wake it, so while it is refused the thread keeps to the big cores.
cpu_set_t g_fast_set, g_big_set;
int g_fast_count = 0, g_fast_check = 0, g_fast_state = -1;   // state: 0 none, 1 big, 2 prime

void find_fast_cores()
{
    long top = 0, second = 0, khz[CPU_SETSIZE] = {};
    for (int c = 0; c < CPU_SETSIZE; c++) {
        char path[96];
        std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
        FILE* f = std::fopen(path, "r");
        if (!f)
            continue;
        if (std::fscanf(f, "%ld", &khz[c]) != 1)
            khz[c] = 0;
        std::fclose(f);
        top = std::max(top, khz[c]);
    }
    for (long k : khz)
        if (k < top)
            second = std::max(second, k);
    CPU_ZERO(&g_fast_set);
    CPU_ZERO(&g_big_set);
    for (int c = 0; c < CPU_SETSIZE; c++) {
        if (khz[c] && khz[c] == top)
            CPU_SET(c, &g_fast_set);
        if (khz[c] && khz[c] >= (second ? second : top))
            CPU_SET(c, &g_big_set);
    }
    g_fast_count = top ? CPU_COUNT(&g_fast_set) : 0;
}

// Pins the calling thread to the prime core if it may, else to the big cores (logged on change).
void pin_to_fast_core()
{
    if (!g_fast_count)
        return;
    cpu_set_t now;
    CPU_ZERO(&now);
    if (sched_getaffinity(0, sizeof now, &now) == 0 && CPU_EQUAL(&now, &g_fast_set))
        return;
    int state = 0;
    if (sched_setaffinity(0, sizeof g_fast_set, &g_fast_set) == 0)
        state = 2;
    else if ((sched_getaffinity(0, sizeof now, &now) == 0 && CPU_EQUAL(&now, &g_big_set))
             || sched_setaffinity(0, sizeof g_big_set, &g_big_set) == 0)
        state = 1;
    if (state != g_fast_state)
        SDL_Log("Fast core: %s", state == 2 ? "on the prime core" : state == 1 ? "on the big cores (the prime core is parked)"
                                                                         : "not allowed");
    g_fast_state = state;
}

}  // namespace

void android_pacing_set_fast_core(bool on)
{
    g_fast_core = on;
}

void android_pacing_set_hint(double target_ms)
{
    g_hint_target_ms = target_ms;
}

void android_pacing_init(SDL_Window* window)
{
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (g_fast_core) {
        find_fast_cores();
        pin_to_fast_core();
    }
    start_hints();
    if (!env || !activity)
        return;
    g_active = SwappyGL_init(env, activity);
    env->DeleteLocalRef(activity);
    if (!g_active) {
        SDL_Log("Swappy could not start; pictures are paced by the port's clock");
        return;
    }
    SwappyGL_setAutoSwapInterval(false);            // always 60 a second, never lowered
    SwappyGL_setSwapIntervalNS(SWAPPY_SWAP_60FPS);
    android_pacing_set_window(window);
}

void android_pacing_set_window(SDL_Window* window)
{
    if (!g_active)
        return;
    if (auto* native = static_cast<ANativeWindow*>(SDL_GetPointerProperty(
            SDL_GetWindowProperties(window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr)))
        SwappyGL_setWindow(native);
}

bool android_pacing_active()
{
    return g_active;
}

double android_pacing_rate()
{
    const uint64_t refresh = SwappyGL_getRefreshPeriodNanos(), interval = SwappyGL_getSwapIntervalNS();
    if (!g_active || refresh == 0)
        return 60.0;
    const uint64_t refreshes = (interval + refresh / 2) / refresh;
    return 1e9 / (double)(refresh * (refreshes ? refreshes : 1));
}

bool android_pacing_swap()
{
    if (g_fast_core && g_fast_count && ++g_fast_check >= 60) {
        g_fast_check = 0;
        pin_to_fast_core();
    }
    if (g_session) {                                // the frame's work: since the last swap returned
        const int64_t t = now_ns();
        if (g_work_start)
            g_report(g_session, t - g_work_start);
    }
    const bool swapped = g_active && SwappyGL_swap(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW));
    if (g_session)
        g_work_start = now_ns();
    return swapped;
}
