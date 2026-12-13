#include <chrono>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

struct Vec4i
{
    int x, y, z, w;
};

struct CollectMapInitialize
{
    int x = 0, y = 0, xy = 0, yx = 0;
};

enum class Behavior
{
    BlockParameters,
    FinalBlock
};

class HMatrix {
public:
    HMatrix& doInitialize(bool on)
    {
        initializing_ = on;
        return *this;
    }
    HMatrix& doneInitialize(bool on)

    {
        ready_ = on;
        initializing_ = !on;
        return *this;
    }
    HMatrix& get(Behavior b)
    {
        std::printf("[matrix] %s\n", b == Behavior::BlockParameters ? "block parameters set" : "final block set");
        return *this;
    }
    void setSuperCoordinates(Vec4i c)
    {
        origin_ = c;
    }
    void power(const CollectMapInitialize& map)
    {
        map_ = map;
        powered_ = true;
    }

    bool ready() const { return ready_; }
    bool powered() const { return powered_; }
    Vec4i origin() const { return origin_; }

private:
    bool initializing_ = false, ready_ = false, powered_ = false;
    Vec4i origin_{ 0, 0, 0, 0 };
    CollectMapInitialize map_;
};

namespace IGNITE {

class Initialize {
public:
    using Step = std::function<bool()>;

    explicit Initialize(HMatrix& matrix) : matrix_(matrix) {}

    bool run(std::initializer_list<Step> steps)
    {
        matrix_.doInitialize(true).get(Behavior::BlockParameters);
        matrix_.setSuperCoordinates({ 5, 5, 5, 5 });              // was InIntToMatrix::SuperCoordinates(...)
        matrix_.doneInitialize(true).get(Behavior::FinalBlock);
        return combinedSafeOrder(steps);                          // was Initialize::CombinedSafeOrder(...)
    }

private:
    static bool combinedSafeOrder(std::initializer_list<Step> steps)
    {
        for (const Step& step : steps)
        {
            if (!step()) return false;
        }
        return true;
    }

    HMatrix& matrix_;
};

} // namespace IGNITE

namespace HOLOGRAM {

struct NamedVec { std::string name; Vec4i v; };

class Create {
public:
    explicit Create(HMatrix& matrix) : matrix_(matrix) {  }

    bool run()
    {
        const Vec4i o = matrix_.origin();
        map_ = { o.x, o.y, o.z, o.w };
        matrix_.power(map_);

        Was: DM Vector[] = NativeBuilder[] = { x(...); y(...); ... }
        table_ = {
            { "x",  { 0, 5, 5, 5 } },
            { "y",  { 5, 5, 5, 0 } },
            { "xy", { 5, 5, 5, 0 } },   // same numbers as "y": intentional?
            { "yx", { 0, 5, 5, 5 } },   // you wrote "ys"; same numbers as "x": intentional?
        };
        done_ = true;
        return true;
    }

    bool ready() const { return done_; }
    const std::vector<NamedVec>& table() const { return table_; }

private:
    HMatrix& matrix_;
    CollectMapInitialize map_;
    std::vector<NamedVec> table_;
    bool done_ = false;
};

class DisplayError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

class Render {
public:
    explicit Render(const Create& create) : create_(create) {  }

    bool run(const std::optional<std::string>& currentInput)
    {
        try {
            stateAdmin_ = create_.ready();                 // was: StateAdmi = (Initialize::Create)
            if (!stateAdmin_) throw DisplayError("Create has not run yet");
            if (!currentInput) throw DisplayError("no input device attached");

            std::printf("[render] input = %s\n", currentInput->c_str());

            for (const NamedVec& e : create_.table())
            {
                std::printf("[render]   %-2s -> (%d, %d, %d, %d)\n", e.name.c_str(), e.v.x, e.v.y, e.v.z, e.v.w);
            }
            return true;
        }
        catch (const DisplayError& err)
        {
            morphOnScreen("System Error, Something went wrong");
            std::printf("  cause: %s\n", err.what());
            return false;
        }
    }

private:
    //MorpEveryLetter / MorpOnScreen: every letter starts as noise and
    //locks into place left to right.
    static void morphOnScreen(const std::string& msg)
    {
        static const char glyphs[] = "#%@*+=<>/\\|01";
        std::mt19937 rng(7);
        std::uniform_int_distribution<size_t> pick(0, sizeof(glyphs) - 2);
        const bool tty = isatty(STDOUT_FILENO);

        for (size_t locked = 0; locked <= msg.size(); ++locked)
        {
            std::string line = msg.substr(0, locked);
            for (size_t i = locked; i < msg.size(); ++i)
                line += (msg[i] == ' ') ? ' ' : glyphs[pick(rng)];

            if (tty)
            {
                std::printf("\r\x1b[31m%s\x1b[0m", line.c_str());
                std::fflush(stdout);
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            else if (locked % 8 == 0 || locked == msg.size()) {
                std::printf("%s\n", line.c_str());          // piped output: show a few frames
            }
        }
        if (tty) std::puts("");
    }

    const Create& create_;
    bool stateAdmin_ = false;
};

} // namespace HOLOGRAM

int main(int argc, char** argv)
{
    const bool fail = (argc > 1 && std::string(argv[1]) == "--fail");

    HMatrix matrix;
    IGNITE::Initialize init(matrix);
    HOLOGRAM::Create create(matrix);
    HOLOGRAM::Render render(create);

    std::optional<std::string> currentInput;
    if (!fail) currentInput = "hand:pinch";

    // Initialize sets up the matrix, then runs Create and Render in safe order.
    const bool ok = init.run({
        [&] { return create.run(); },
        [&] { return render.run(currentInput); },
    });
    if (!ok) return 1;

    //Loop(): a lambda, can't define a function inside main.
    auto loop = [&] { return render.run(currentInput); };
    for (int cycle = 0; cycle < 2; ++cycle) loop();

    return 0;
}
