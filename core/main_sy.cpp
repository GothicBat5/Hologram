#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <sys/ioctl.h>
#include <unistd.h>

struct Vec3 {
    float x, y, z;
};

struct alignas(16) Vec4 {
    float x, y, z, w;
};
static_assert(sizeof(Vec4) == 16, "asm assumes 16-byte vertices");

static inline Vec3 lerp(Vec3 a, Vec3 b, float t)
{
    return {
        a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t
    };
}
static inline float dist(Vec3 a, Vec3 b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

struct Mat4 {
    float m[16] = {};

    static Mat4 identity()
    {
        Mat4 r; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.f;
        return r;
    }
    static Mat4 translate(Vec3 t)
    {
        Mat4 r = identity();
        r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
        return r;
    }
    static Mat4 rotX(float a)
    {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[5] = c;
        r.m[6] = s;
        r.m[9] = -s;
        r.m[10] = c;
        return r;
    }
    static Mat4 rotY(float a)
    {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[0] = c;
        r.m[2] = -s;
        r.m[8] = s;
        r.m[10] = c;
        return r;
    }
    static Mat4 rotZ(float a)
    {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[0] = c;
        r.m[1] = s;
        r.m[4] = -s;
        r.m[5] = c;
        return r;
    }

    static Mat4 perspective(float fovy, float aspect, float n, float f) {
        Mat4 r;
        float t = 1.f / std::tan(fovy * 0.5f);
        r.m[0] = t / aspect;
        r.m[5] = t;
        r.m[10] = (f + n) / (n - f);
        r.m[11] = -1.f;
        r.m[14] = 2.f * f * n / (n - f);
        return r;
    }
    Mat4 operator*(const Mat4& b) const {
        Mat4 r;
        for (int c = 0; c < 4; ++c)
        {
            for (int row = 0; row < 4; ++row)
            {
                float s = 0.f;
                for (int k = 0; k < 4; ++k)
                {
                    s += m[k * 4 + row] * b.m[c * 4 + k];
                }
                r.m[c * 4 + row] = s;
            }
        }
        return r;
    }
    Vec3 apply(Vec3 p) const {
        return { m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
                 m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                 m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14] };
    }
};

#if defined(__x86_64__)
#define HOLO_HAS_ASM 1

extern "C" void holo_project_sse(const Vec4* in, Vec4* out, const float* mat, size_t n);
#endif

static void project_scalar(const Vec4* in, Vec4* out, const float* M, size_t n)
{
    for (size_t i = 0; i < n; ++i)
    {
        const Vec4 v = in[i];

        float cx = M[0] * v.x + M[4] * v.y + M[8]  * v.z + M[12] * v.w;
        float cy = M[1] * v.x + M[5] * v.y + M[9]  * v.z + M[13] * v.w;
        float cz = M[2] * v.x + M[6] * v.y + M[10] * v.z + M[14] * v.w;
        float cw = M[3] * v.x + M[7] * v.y + M[11] * v.z + M[15] * v.w;
        out[i] = { cx / cw, cy / cw, cz / cw, cw };
    }
}

static void project(const Vec4* in, Vec4* out, const float* M, size_t n, bool useAsm) {
#ifdef HOLO_HAS_ASM

    if (useAsm)
    {
        holo_project_sse(in, out, M, n);
        return;
    }
#endif
    (void)useAsm;
    project_scalar(in, out, M, n);
}

struct Segment
{
    uint32_t a, b;
    float glow;
};

struct Geometry {
    std::vector<Vec4> verts;
    std::vector<Segment> segs;

    void clear()
    {
        verts.clear();
        segs.clear();
    }
    void line(const Mat4& model, Vec3 a, Vec3 b, float glow)
    {
        Vec3 pa = model.apply(a), pb = model.apply(b);
        uint32_t i = static_cast<uint32_t>(verts.size());
        verts.push_back({ pa.x, pa.y, pa.z, 1.f });
        verts.push_back({ pb.x, pb.y, pb.z, 1.f });
        segs.push_back({ i, i + 1, glow });
    }
};

constexpr float kPi = 3.14159265358979f;

struct Widget {
    std::string name;
    Vec3 pos{ 0, 0, -4 };
    float radius = 1.f;     // interaction radius
    float energy = 0.6f;    // brightness; eases toward a state-dependent target
    bool focused = false, grabbed = false;

    virtual ~Widget() = default;
    void tick(float dt)
    {
        float target = grabbed ? 1.5f : focused ? 1.0f : 0.6f;
        energy += (target - energy) * (1.f - std::exp(-8.f * dt));
    }
    virtual void emit(Geometry& g, float t) const = 0;
};

struct PanelWidget : Widget {
    float phase;
    PanelWidget(std::string n, Vec3 p, float ph) : phase(ph)
    {
        name = std::move(n);
        pos = p; radius = 0.9f;
    }

    void emit(Geometry& g, float t) const override {
        float bob = std::sin(t * 0.9f + phase) * 0.06f;
        Mat4 M = Mat4::translate({ pos.x, pos.y + bob, pos.z }) * Mat4::rotY(std::sin(t * 0.5f + phase) * 0.22f);

        const float hw = 0.8f, hh = 0.5f, depth = 0.06f, e = energy;

        Vec3 c[4] = {
                        { -hw, -hh, 0 },
                        { hw, -hh, 0 },
                        { hw, hh, 0 },
                        { -hw, hh, 0 }
        };

        for (int i = 0; i < 4; ++i)
        {
            Vec3 a = c[i], b = c[(i + 1) % 4];
            Vec3 a2 = a, b2 = b; a2.z = b2.z = -depth;
            g.line(M, a, b, e * 0.9f);        // front edge
            g.line(M, a2, b2, e * 0.35f);     // back edge (gives the slab volume)
            g.line(M, a, a2, e * 0.35f);      // depth strut
        }
        g.line(M,
            { -hw + 0.05f, hh - 0.15f, 0 },
            { hw - 0.05f, hh - 0.15f, 0 }, e * 0.7f);   // header rule
        g.line(M,
            { -hw + 0.05f, hh - 0.08f, 0 },
            { -hw + 0.45f, hh - 0.08f, 0 }, e * 1.1f);  // "title"

        const int bars = 8;
        for (int i = 0; i < bars; ++i)
        {
            float x = -hw + 0.15f + i * 0.185f;
            float h = (0.5f + 0.5f * std::sin(t * 2.2f + i * 0.9f + phase)) * 0.55f + 0.04f;
            float y0 = -hh + 0.08f;
            g.line(M, { x, y0, 0 }, { x, y0 + h, 0 }, e);
            g.line(M, { x - 0.05f, y0 + h, 0 }, { x + 0.05f, y0 + h, 0 }, e * 1.1f);
        }
    }
};

struct RingWidget : Widget {
    RingWidget(std::string n, Vec3 p) { name = std::move(n); pos = p; radius = 1.0f; }

    void emit(Geometry& g, float t) const override {
        Mat4 base = Mat4::translate(pos) * Mat4::rotX(0.9f);
        Mat4 outer = base * Mat4::rotZ(t * 0.3f);
        Mat4 inner = base * Mat4::rotZ(-t * 0.8f);
        const int N = 64;
        const float r = 0.9f, e = energy;
        const float value = 0.5f + 0.4f * std::sin(t * 0.7f);

        auto pt = [](float rad, float a)
        {
            return Vec3{ rad * std::cos(a), rad * std::sin(a), 0.f };
        };

        for (int i = 0; i < N; ++i)
        {
            float a0 = 2.f * kPi * i / N, a1 = 2.f * kPi * (i + 1) / N;
            g.line(outer, pt(r, a0), pt(r, a1), e * 0.6f);
            g.line(outer, pt(r * 0.72f, a0), pt(r * 0.72f, a1), e * 0.3f);

            if (i < value * N) g.line(inner, pt(r * 0.84f, a0), pt(r * 0.84f, a1), e * 1.3f);
            if (i % 8 == 0) g.line(outer, pt(r, a0), pt(r * 1.12f, a0), e);
        }
        g.line(base, { -0.1f, 0, 0 }, { 0.1f, 0, 0 }, e);
        g.line(base, { 0, -0.1f, 0 }, { 0, 0.1f, 0 }, e);
    }
};

struct GlobeWidget : Widget {
    GlobeWidget(std::string n, Vec3 p) { name = std::move(n); pos = p; radius = 0.9f; }

    void emit(Geometry& g, float t) const override {
        Mat4 M = Mat4::translate({ pos.x, pos.y + std::sin(t * 0.8f) * 0.05f, pos.z }) * Mat4::rotX(0.35f) * Mat4::rotY(t * 0.4f);
        const float r = 0.8f, e = energy;
        const int S = 48;

        for (int lat = -60; lat <= 60; lat += 30)
        {
            float la = lat * kPi / 180.f, rr = r * std::cos(la), y = r * std::sin(la);

            for (int i = 0; i < S; ++i)
            {
                float a0 = 2.f * kPi * i / S, a1 = 2.f * kPi * (i + 1) / S;
                g.line(M, { rr * std::cos(a0), y, rr * std::sin(a0) }, { rr * std::cos(a1), y, rr * std::sin(a1) }, e * (lat == 0 ? 0.9f : 0.5f));
            }
        }
        for (int j = 0; j < 6; ++j)
        {
            float phi = j * kPi / 6.f;
            for (int i = 0; i < S; ++i)
            {
                float a0 = 2.f * kPi * i / S, a1 = 2.f * kPi * (i + 1) / S;
                g.line(M, { r * std::cos(a0) * std::cos(phi), r * std::sin(a0), r * std::cos(a0) * std::sin(phi) },
                          { r * std::cos(a1) * std::cos(phi), r * std::sin(a1), r * std::cos(a1) * std::sin(phi) }, e * 0.45f);
            }
        }
    }
};

struct HandState
{
    Vec3 tip;
    bool pinch;
};
struct SimulatedHandTracker {

    HandState sample(float t) const {
        HandState h;
        h.tip = { std::sin(t * 0.7f) * 2.2f, std::sin(t * 1.1f) * 0.8f, -4.0f + std::sin(t * 0.5f) * 0.7f };
        float ph = std::fmod(t, 6.f);
        h.pinch = ph > 3.5f && ph < 5.0f;
        return h;
    }
};

class Scene {
public:
    std::vector<std::unique_ptr<Widget>> widgets;
    Widget* focused = nullptr;
    Widget* grabbed = nullptr;

    Scene() {
        widgets.emplace_back(new PanelWidget("TELEMETRY", { -2.1f, 0.3f, -4.6f }, 0.f));
        widgets.emplace_back(new GlobeWidget("WORLD", { 0.f, 0.1f, -4.2f }));
        widgets.emplace_back(new RingWidget("REACTOR", { 2.1f, 0.2f, -4.6f }));
        widgets.emplace_back(new PanelWidget("COMMS", { 0.2f, -1.0f, -3.4f }, 2.f));
    }

    void interact(const HandState& h, float dt)
    {
        if (grabbed)
        {
            if (h.pinch) grabbed->pos = lerp(grabbed->pos, h.tip, 1.f - std::exp(-12.f * dt));

            else {
                grabbed->grabbed = false; grabbed = nullptr;
            }
        }
        if (!grabbed)
        {
            Widget* best = nullptr; float bd = 1e9f;
            for (auto& w : widgets)
            {
                float d = dist(w->pos, h.tip);
                if (d < bd)
                {
                    bd = d;
                    best = w.get();
                }
            }

            focused = (best && bd < best->radius + 0.8f) ? best : nullptr;

            if (h.pinch && !prevPinch_ && focused)
            {
                grabbed = focused;
                grabbed->grabbed = true;
            }
        }
        else {
            focused = grabbed;
        }
        prevPinch_ = h.pinch;

        for (auto& w : widgets)
        { w->focused = (w.get() == focused);
            w->tick(dt);
        }
    }

    void emit(Geometry& g, float t, const HandState& h) const {
        g.clear();
        Mat4 I = Mat4::identity();

        const float fy = -1.8f;
        for (int i = -4; i <= 4; ++i)
        {
            g.line(I, { float(i), fy, -2.f }, { float(i), fy, -8.f }, 0.16f);
        }
        for (int k = 2; k <= 8; ++k) g.line(I, { -4.f, fy, -float(k) }, { 4.f, fy, -float(k) }, 0.16f);

        for (auto& w : widgets) w->emit(g, t);

        float s = h.pinch ? 0.07f : 0.15f, c = h.pinch ? 1.8f : 1.2f;
        g.line(I, { h.tip.x - s, h.tip.y, h.tip.z }, { h.tip.x + s, h.tip.y, h.tip.z }, c);
        g.line(I, { h.tip.x, h.tip.y - s, h.tip.z }, { h.tip.x, h.tip.y + s, h.tip.z }, c);
        g.line(I, { h.tip.x, h.tip.y, h.tip.z - s }, { h.tip.x, h.tip.y, h.tip.z + s }, c);
        g.line(I, h.tip, { h.tip.x, fy, h.tip.z }, 0.22f);
        g.line(I, { h.tip.x - 0.2f, fy, h.tip.z }, { h.tip.x + 0.2f, fy, h.tip.z }, 0.5f);
        g.line(I, { h.tip.x, fy, h.tip.z - 0.2f }, { h.tip.x, fy, h.tip.z + 0.2f }, 0.5f);
    }

private:
    bool prevPinch_ = false;
};

class Renderer {
public:
    int W = 100, H = 32;
    std::vector<float> acc;

    void resize(int w, int h) { W = w; H = h; acc.assign(size_t(W) * H, 0.f); }
    void clear() { std::fill(acc.begin(), acc.end(), 0.f); }

    void plot(int x, int y, float v)
    {
        if (static_cast<unsigned>(x) < static_cast<unsigned>(W) && static_cast<unsigned>(y) < static_cast<unsigned>(H))
            acc[size_t(y) * W + x] += v;   // additive: light adds up
    }

    void line(float x0, float y0, float x1, float y1, float g0, float g1)
    {
        float dx = x1 - x0, dy = y1 - y0;
        int steps = static_cast<int>(std::ceil(std::max(std::fabs(dx), std::fabs(dy))));
        if (steps > 600) return;
        if (steps < 1) steps = 1;

        for (int i = 0; i <= steps; ++i)
        {
            float u = float(i) / steps;
            plot(int(std::lround(x0 + dx * u)), int(std::lround(y0 + dy * u)), g0 + (g1 - g0) * u);
        }
    }

    void rasterize(const Geometry& geo, const std::vector<Vec4>& proj)
    {
        const float near = 0.1f;

        for (const Segment& s : geo.segs)
        {
            const Vec4 &A = proj[s.a], &B = proj[s.b];
            if (A.w < near || B.w < near) continue;
            if (std::fabs(A.x) > 30.f || std::fabs(A.y) > 30.f || std::fabs(B.x) > 30.f || std::fabs(B.y) > 30.f) continue;

            auto sx = [&](float x) {
                return (x * 0.5f + 0.5f) * (W - 1);
            };
            auto sy = [&](float y) {
                return (1.f - (y * 0.5f + 0.5f)) * (H - 1);
            };
            auto atten = [&](float w) {
                return std::clamp(4.5f / w, 0.25f, 1.1f);
            };   // far light fades
            line(sx(A.x), sy(A.y), sx(B.x), sy(B.y), s.glow * atten(A.w) * 0.55f, s.glow * atten(B.w) * 0.55f);
        }
    }

    std::string present(const std::string& hud, float t) const {
        static const char ramp[] = " .:-=+*#%@";
        std::string out;
        out.reserve(size_t(W) * H * 8);
        out += "\x1b[H";
        float bandY = std::fmod(t * 9.f, float(H) + 14.f) - 7.f;
        char buf[40];

        for (int y = 0; y < H; ++y)
        {
            float sl = (y & 1) ? 0.8f : 1.f;
            float dy = y - bandY, band = 1.f + 0.7f * std::exp(-dy * dy / 5.f);
            int prev = -1;

            for (int x = 0; x < W; ++x)
            {
                float v = acc[size_t(y) * W + x] * sl * band;
                if (v < 0.06f)
                {
                    out += ' ';
                    continue;
                }
                v = std::min(v, 1.f);
                int idx = 1 + int(v * 8.99f);
                float s = 0.3f + 0.7f * v, w3 = v * v * v;
                int r = int(255.f * w3);
                int g = int(std::min(255.f, 200.f * s + 55.f * w3));
                int b = int(std::min(255.f, 255.f * s));
                int packed = (r << 16) | (g << 8) | b;

                if (packed != prev)
                {
                    int n = std::snprintf(buf, sizeof buf, "\x1b[38;2;%d;%d;%dm", r, g, b);
                    out.append(buf, size_t(n));
                    prev = packed;
                }
                out += ramp[idx];
            }
            out += "\x1b[0m\r\n";
        }
        std::string line = hud.substr(0, size_t(W));
        line.resize(size_t(W), ' ');
        out += "\x1b[38;2;110;255;255m";
        out += line;
        out += "\x1b[0m";
        return out;
    }
};

static volatile std::sig_atomic_t g_quit = 0;
static void on_sigint(int)
{
    g_quit = 1;
}

static double now_sec()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static Mat4 make_view_proj(float t, float aspect)
{
    Mat4 view = Mat4::rotY(std::sin(t * 0.2f) * 0.08f);   // slow parallax sway
    return Mat4::perspective(1.0f, aspect, 0.1f, 50.f) * view;
}

static int run_bench(Scene& scene)
{
    HandState h = SimulatedHandTracker().sample(1.f);
    Geometry geo;
    scene.emit(geo, 1.f, h);
    Mat4 vp = make_view_proj(1.f, 2.f);
    std::vector<Vec4> a(geo.verts.size()), b(geo.verts.size());
    const int iters = 4000;
    std::printf("%zu vertices, %d iterations\n", geo.verts.size(), iters);

    double t0 = now_sec();
    for (int i = 0; i < iters; ++i) project_scalar(geo.verts.data(), b.data(), vp.m, geo.verts.size());
    double tScalar = now_sec() - t0;
    std::printf("C++ scalar : %.1f ns/vertex\n", tScalar * 1e9 / (double(iters) * geo.verts.size()));

#ifdef HOLO_HAS_ASM
    t0 = now_sec();
    for (int i = 0; i < iters; ++i) holo_project_sse(geo.verts.data(), a.data(), vp.m, geo.verts.size());
    double tAsm = now_sec() - t0;
    std::printf("SSE asm    : %.1f ns/vertex  (%.2fx)\n", tAsm * 1e9 / (double(iters) * geo.verts.size()), tScalar / tAsm);

    float maxDiff = 0.f;
    for (size_t i = 0; i < a.size(); ++i)
    {
        maxDiff = std::max({ maxDiff, std::fabs(a[i].x - b[i].x), std::fabs(a[i].y - b[i].y), std::fabs(a[i].z - b[i].z), std::fabs(a[i].w - b[i].w) });
    }
    std::printf("max |asm - C++| over all vertices: %g\n", maxDiff);
    return maxDiff < 1e-3f ? 0 : 1;
#else
    std::printf("(no x86-64 assembly path on this CPU)\n");
    return 0;
#endif
}

int main(int argc, char** argv)
{
    int maxFrames = -1, W = 0, H = 0;
    bool useAsm = true, bench = false;

    for (int i = 1; i < argc; ++i)
    {
        if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) maxFrames = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--size") && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &W, &H);
        else if (!std::strcmp(argv[i], "--no-asm")) useAsm = false;
        else if (!std::strcmp(argv[i], "--bench")) bench = true;
    }

    Scene scene;
    if (bench) return run_bench(scene);

    const bool tty = isatty(STDOUT_FILENO);
    if (W <= 0 || H <= 0)
    {
        winsize ws{};
        if (tty && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        {
            W = std::min<int>(ws.ws_col, 180);
            H = std::max<int>(ws.ws_row - 1, 16);
        }
        else {
            W = 100; H = 32;
        }
    }
    Renderer rend;
    rend.resize(W, H);
    const float aspect = float(W) / (2.f * float(H));   // terminal cells are ~2x taller than wide

    std::signal(SIGINT, on_sigint);
    if (tty) std::fputs("\x1b[?1049h\x1b[?25l\x1b[2J", stdout);

    SimulatedHandTracker tracker;
    Geometry geo;
    std::vector<Vec4> proj;
    const double start = now_sec();
    double last = start, fps = 30.0;
    const auto frameTime = std::chrono::microseconds(33333);
    auto next = std::chrono::steady_clock::now();
    std::string frame;

    for (int f = 0; !g_quit && (maxFrames < 0 || f < maxFrames); ++f)
    {
        double now = now_sec();
        float t = float(now - start), dt = float(std::min(now - last, 0.1));
        last = now;
        if (dt > 0) fps += (1.0 / dt - fps) * 0.1;

        HandState hand = tracker.sample(t);
        scene.interact(hand, dt);
        scene.emit(geo, t, hand);

        proj.resize(geo.verts.size());
        project(geo.verts.data(), proj.data(), make_view_proj(t, aspect).m, geo.verts.size(), useAsm);

        rend.clear();
        rend.rasterize(geo, proj);

        char hud[256];
        std::snprintf(hud, sizeof hud, " HOLO-UI | %2.0f fps | verts %zu | proj: %s | focus: %-9s %s",
                      fps, geo.verts.size(),
#ifdef HOLO_HAS_ASM
                      useAsm ? "SSE asm" : "C++    ",
#else
                      "C++    ",
#endif
                      scene.focused ? scene.focused->name.c_str() : "-",
                      scene.grabbed ? "[GRABBED]" : hand.pinch ? "[pinch]" : "");
        frame = rend.present(hud, t);
        std::fwrite(frame.data(), 1, frame.size(), stdout);
        std::fflush(stdout);

        next += frameTime;
        std::this_thread::sleep_until(next);
    }

    if (tty) std::fputs("\x1b[?25h\x1b[?1049l", stdout);
    else std::fputc('\n', stdout);

    return 0;
}
