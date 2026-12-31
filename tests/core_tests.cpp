#include "../src/core/code_scan.h"
#include "../src/core/ini_check.h"
#include "../src/core/perf.h"
#include "../src/core/speed_test.h"

#include <random>
#include "check.h"
#include "fake_db.h"

using namespace fo4;

static const char* kSettings =
    "# comment\n"
    "bDead:General\t10\tini\tnone\tfalse\t\t\n"
    "iAlive:General\t28\tini\tread\t5\t100,200\t\n"
    "iAlive:Other\t40\tini\tread\t\t\t\n"
    "fRate:General\t58\tini\tread\t1.5\t\t\n"
    "bFlag:Display\t70\tini\tread\t\t\t\n"
    "iPref:Display\t88\tprefs\tread\t\t\t\n"
    "iOdd:General\tA0\tini\tlimited\t4\t100\tOnly for show.\n"
    "\tB8\tini\tread\t\t\t\n";

static const Finding& At(const Report& r, size_t source, int line)
{
    for (const Finding& f : r.findings)
        if (f.source == source && f.line == line)
            return f;
    static const Finding none;
    CHECK(!"no finding for this line");
    return none;
}

static void TestParser()
{
    const IniFile f = ParseIni("a.ini",
        "orphan=1\n[General]\r\n  iA = 1 \r\nIA=2\n;iB=3\nnonsense\n//note\nsC=\"quoted text\"\n[Other]\niA=4\n[general]\niA=5\niNew=6\n");
    CHECK_EQUAL(f.entries.size(), 6u);
    CHECK_EQUAL(f.entries[0].value, "1");
    CHECK(!f.entries[0].shadowed);
    CHECK(f.entries[1].shadowed && f.entries[1].shadowedBy == 3);
    CHECK_EQUAL(f.entries[2].value, "quoted text");
    CHECK(!f.entries[3].shadowed);
    CHECK(f.entries[4].repeatedSection && f.entries[4].shadowedBy == 3);
    CHECK(f.entries[5].repeatedSection && f.entries[5].shadowedBy == 0);
    CHECK_EQUAL(f.problems.size(), 2u);

    CHECK_EQUAL(ParseIni("b", "\xEF\xBB\xBF[General]\niA=1\n").problems.size(), 1u);
    const IniFile bom = ParseIni("b", "\xEF\xBB\xBF[General]\niA=1\n[Other]\niA=2\n[General]\niA=3\n");
    CHECK(bom.entries[0].hiddenByFormat && bom.entries[0].shadowed);
    CHECK(!bom.entries[1].shadowed && !bom.entries[2].shadowed);
    CHECK_EQUAL(ParseIni("b", "\xEF\xBB\xBF\n[General]\niA=1\n").problems.size(), 0u);
    CHECK(ParseIni("c", "").entries.empty());
    CHECK(ParseIni("c", "[unclosed").entries.empty());
    CHECK_EQUAL(ParseIni("c", "[S]\n=\n==\n").entries.size(), 2u);
    CHECK_EQUAL(HideUserNames("a C:\\Users\\Jo Bloggs\\x\nc:/USERS/jo/y users\\z C:\\Users\\jo"), "a C:\\Users\\...\\x\nc:/USERS/.../y users\\z C:\\Users\\...");
    CHECK_EQUAL(HideUserNames("users"), "users");
    CHECK(!LoadIni("d", "/no/such/file.ini").readable);
}

static void TestValues()
{
    std::string warning;
    CHECK_EQUAL(StoredValue("bX", "true", warning), "0");
    CHECK(!warning.empty());
    CHECK_EQUAL(StoredValue("bX", "false", warning), "0");
    CHECK(warning.empty());
    CHECK_EQUAL(StoredValue("bX", "2", warning), "1");
    CHECK_EQUAL(StoredValue("bX", "1 ; on", warning), "1");
    CHECK(warning.empty());
    CHECK_EQUAL(StoredValue("iX", "-12", warning), "-12");
    CHECK(warning.empty());
    CHECK_EQUAL(StoredValue("iX", "1.9", warning), "1");
    CHECK(!warning.empty());
    CHECK_EQUAL(StoredValue("uX", "4294967295", warning), "4294967295");
    CHECK_EQUAL(StoredValue("fX", "0.50", warning), "0.5");
    CHECK(warning.empty());
    StoredValue("fX", "1,5", warning);
    CHECK(!warning.empty());
    CHECK_EQUAL(StoredValue("fX", "fast", warning), "");
    CHECK(!warning.empty());
    CHECK(SameValue("fX", "1.50000", "1.5"));
    CHECK(!SameValue("fX", "0.1", "0.2"));
    CHECK(SameValue("bX", "1", "5"));
    CHECK(!SameValue("sX", "a", "b"));
}

static void TestVerdicts()
{
    SettingDatabase db;
    CHECK(db.Parse(kSettings));
    CHECK_EQUAL(db.All().size(), 8u);
    CHECK_EQUAL(db.ByOffset(0x28)->readers.size(), 2u);

    std::vector<IniSource> files = {
        { ParseIni("Fallout4.ini", "[General]\nbDead=1\niAlive=7\nfRate=1.5\niOdd=9\niNobody=1\niPref=3\n[Display]\niPref=1\nbFlag=true\n"), IniRole::Main },
        { ParseIni("Fallout4Custom.ini", "[General]\nIALIVE=8\n[Display]\niPref=0\n"), IniRole::Custom },
        { ParseIni("Fallout4Prefs.ini", "[Display]\niPref=2\nbFlag=1\n"), IniRole::Prefs },
        { ParseIni("Mod.ini", "[General]\niAlive=9\n"), IniRole::Plugin },
    };
    Report r = CheckInis(files, db);
    CHECK_EQUAL(At(r, 0, 2).headline, "Never used");
    CHECK_EQUAL(At(r, 0, 3).headline, "Overridden");
    CHECK_EQUAL(At(r, 0, 4).headline, "Same as default");
    CHECK_EQUAL(At(r, 0, 5).headline, "Not what it seems");
    CHECK(At(r, 0, 6).verdict == Verdict::Unknown);
    CHECK_EQUAL(At(r, 0, 7).headline, "Wrong section");
    CHECK_EQUAL(At(r, 0, 9).headline, "Overridden");
    CHECK_EQUAL(At(r, 0, 10).headline, "Bad value");
    CHECK_EQUAL(At(r, 1, 2).headline, "A mod changes this");
    CHECK_EQUAL(At(r, 1, 4).headline, "Wrong file");
    CHECK_EQUAL(At(r, 2, 2).headline, "Works");
    CHECK_EQUAL(At(r, 2, 3).headline, "Wrong file");
    CHECK_EQUAL(At(r, 3, 2).headline, "Works");
    CHECK(FormatReport(r, files).find("Never used") != std::string::npos);

    // In the running game: real names, and live values.
    db.Learn(0xB8, "iNobody:General", false);
    db.Learn(0x500, "iBrandNew:General", true);
    db.SetComplete();
    r = CheckInis(files, db, [](const SettingInfo& s) -> std::optional<std::string> {
        return s.offset == 0x88 ? "4" : s.offset == 0x28 ? "9" : std::optional<std::string>();
    });
    CHECK_EQUAL(At(r, 0, 6).headline, "Works");
    CHECK_EQUAL(At(r, 2, 2).headline, "Changed in game");
    CHECK_EQUAL(At(r, 3, 2).headline, "Works");
    CHECK_EQUAL(At(r, 3, 2).live, "9");
    CHECK(db.Find("ibrandnew", "GENERAL") != nullptr);

    files = { { ParseIni("Fallout4.ini", "[General]\niUnheard=1\n"), IniRole::Main } };
    r = CheckInis(files, db);
    CHECK_EQUAL(At(r, 0, 2).headline, "Not a Fallout 4 setting");
}

static void TestCleaning()
{
    SettingDatabase db;
    CHECK(db.Parse(kSettings));
    const std::string text = "; mine\r\n[General]\r\nbDead=1\r\niAlive=7\r\n  iAlive = 8\r\niOdd=9\r\niNobody=1\r\niPref=3\r\n\r\n[Display]\r\nbFlag=1";
    std::vector<IniSource> files = { { ParseIni("Fallout4.ini", text), IniRole::Main },
                                     { ParseIni("Fallout4Custom.ini", "[General]\niAlive=9\n[Display]\niPref=1\n"), IniRole::Custom } };
    const Report before = CheckInis(files, db);
    int removed = 0;
    const std::string clean = CleanedIni(before, files, 0, &removed);
    CHECK_EQUAL(removed, 3);
    CHECK_EQUAL(clean, "; mine\r\n[General]\r\n; [Never used] bDead=1\r\niAlive=7\r\n; [Duplicate line]   iAlive = 8\r\niOdd=9\r\niNobody=1\r\n"
                       "; [Wrong section] iPref=3\r\n\r\n[Display]\r\nbFlag=1");
    CHECK_EQUAL(CleanedIni(before, files, 1), "[General]\niAlive=9\n[Display]\n; [Wrong file] iPref=1\n");
    // Checking the cleaned file finds nothing more to switch off.
    files[0].file = ParseIni("Fallout4.ini", clean);
    CleanedIni(CheckInis(files, db), files, 0, &removed);
    CHECK_EQUAL(removed, 0);
}

static void TestPluginList()
{
    const auto names = ActivePluginInis("# made by a tool\r\n*First Mod.esp\r\nOff.esp\r\n*Second.ESL\n*first mod.esm\n*notes.txt\n*\n*Last.esm");
    CHECK_EQUAL(names.size(), 3u);
    CHECK_EQUAL(names.at(0), "First Mod.ini");
    CHECK_EQUAL(names.at(1), "Second.ini");
    CHECK_EQUAL(names.at(2), "Last.ini");
    CHECK(ActivePluginInis("").empty());
}

static void TestFunctions()
{
    FunctionDatabase db;
    std::string error;
    CHECK(db.Parse(PackFunctions({ { 0x1000, 0x20, "Actor::Kill(Actor *)", { 1, 2 } }, { 0x1020, 0x10, "", { 2 } }, { 0x1040, 0x30, "ActorKiller::Run()", {} } }), error));
    CHECK_EQUAL(db.Count(), 3u);
    CHECK_EQUAL(db.Name(1), "sub_1020");
    CHECK_EQUAL(db.Find(0x101F), 0u);
    CHECK_EQUAL(db.Find(0x1035), FunctionDatabase::npos);
    CHECK_EQUAL(db.Find(0), FunctionDatabase::npos);
    CHECK_EQUAL(db.UsedBy(2).size(), 2u);
    CHECK_EQUAL(db.Uses(2).size(), 0u);
    size_t total = 0;
    CHECK_EQUAL(db.Search("KILL actor", 10, &total).at(0), 0u);
    CHECK_EQUAL(total, 2u);
    CHECK_EQUAL(db.Search("kill", 10).at(0), 0u);
    CHECK_EQUAL(db.Search("0x140001045", 10).at(0), 2u);
    CHECK_EQUAL(db.Search("sub_1020", 10).at(0), 1u);
    CHECK(db.Search("   ", 10).empty());
    CHECK(db.Search("zebra", 10).empty());
    CHECK_EQUAL(db.SourceUrl(0), "https://github.com/momusdigital/f4_decomp/blob/abc/src/a.cpp#L7");

    std::vector<char> bad = PackFunctions({ { 0x1000, 0x20, "A", { 0 } } });
    for (size_t cut = 0; cut < bad.size(); ++cut)
        CHECK(!FunctionDatabase().Parse(std::vector<char>(bad.begin(), bad.begin() + static_cast<std::ptrdiff_t>(cut)), error));
}

static void TestPatches()
{
    constexpr uint64_t base = 0x140000000, foreign = 0x150000000;
    std::vector<uint8_t> image(0x3000, 0xCC);
    const auto put = [&image](uint32_t at, std::initializer_list<int> bytes) {
        for (const int b : bytes)
            image[at++] = static_cast<uint8_t>(b);
    };
    const auto rel = [&image](uint32_t at, uint8_t opcode, uint64_t target) {
        const int32_t offset = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(base + at + 5));
        image[at] = opcode;
        std::memcpy(&image[at + 1], &offset, 4);
    };
    put(0x1000, { 0x48, 0x83, 0xEC, 0x28 });          // untouched: sub rsp; call inside; add rsp; ret
    rel(0x1004, 0xE8, base + 0x1100);
    put(0x1009, { 0x48, 0x83, 0xC4, 0x28, 0xC3 });
    rel(0x1100, 0xE9, foreign);                        // whole function replaced
    put(0x1200, { 0x48, 0x83, 0xEC, 0x28 });          // one call replaced
    rel(0x1204, 0xE8, foreign + 0x40);
    put(0x1209, { 0x48, 0x83, 0xC4, 0x28, 0xC3 });
    rel(0x1300, 0xE9, base + 0x1000);                  // the game's own jump
    put(0x1400, { 0xFF, 0x25, 0, 0, 0, 0 });           // jmp [rip] with the target beside it
    std::memcpy(&image[0x1406], &foreign, 8);
    put(0x1500, { 0xFF, 0x25, 0xFA, 0x0A, 0, 0 });     // import thunk: reads 0x2000, far from the code
    std::memcpy(&image[0x2000], &foreign, 8);
    rel(0x1600, 0xE8, foreign + 0x900000);             // random data that looks like a call: nobody owns the target
    FunctionDatabase db;
    std::string error;
    CHECK(db.Parse(PackFunctions({ { 0x1000, 14, "a", {} }, { 0x1100, 40, "b", {} }, { 0x1200, 14, "c", {} }, { 0x1300, 5, "d", {} },
                                   { 0x1400, 20, "e", {} }, { 0x1500, 6, "f", {} }, { 0x1600, 20, "g", {} }, { 0x2FF8, 0x40, "h", {} } }), error));
    const auto found = FindPatches(image.data(), image.size(), base, db, [&](uint64_t a) {
        return a >= foreign && a < foreign + 0x1000 ? std::string("mod.dll") : std::string();
    });
    CHECK_EQUAL(found.size(), 3u);
    if (found.size() == 3) {
        CHECK(found[0].function == 1 && found[0].kind == CodePatch::Function && found[0].owner == "mod.dll");
        CHECK(found[1].function == 2 && found[1].kind == CodePatch::Call && found[1].offset == 0x1204);
        CHECK(found[2].function == 4 && found[2].kind == CodePatch::Function);
    }

    // Class tables: a, then a mod's function, then c; the type information of the next class ends the table.
    const uint64_t words[] = { base + 0x1000, foreign + 8, base + 0x1200, base + 0x2100, base + 0x1000, 0x3FF0000000000000 };
    std::memcpy(&image[0x2800], words, sizeof words);
    const auto tables = ParseTables("# note\n2820\tSecond\r\n2800\tFirst (as Base)\nbad line\n");
    CHECK_EQUAL(tables.size(), 2u);
    CHECK_EQUAL(tables.at(0).name, "First (as Base)");
    CHECK_EQUAL(tables.at(1).name, "Second");
    std::vector<TableEntry> entries;
    std::vector<CodePatch> changed;
    ReadTables(image.data(), image.size(), base, db, tables, [&](uint64_t a) {
        return a >= foreign && a < foreign + 0x1000 ? std::string("mod.dll") : std::string();
    }, entries, changed);
    CHECK_EQUAL(entries.size(), 3u);
    if (entries.size() == 3) {
        CHECK(entries[0].function == 0 && entries[0].table == 0 && entries[0].slot == 0);
        CHECK(entries[1].function == 0 && entries[1].table == 1 && entries[1].slot == 0);
        CHECK(entries[2].function == 2 && entries[2].table == 0 && entries[2].slot == 2);
    }
    CHECK_EQUAL(changed.size(), 1u);
    if (!changed.empty()) {
        CHECK_EQUAL(changed[0].entry, "First (as Base), entry 1");
        CHECK(changed[0].kind == CodePatch::Table && changed[0].offset == 0x2808);
    }
    const std::vector<ClassTable> outside = { { 0xFFFFFFF0, "Outside" }, { static_cast<uint32_t>(image.size()) - 4, "Edge" } };
    ReadTables(image.data(), image.size(), base, db, outside, [](uint64_t) { return std::string("x"); }, entries, changed);
    CHECK(entries.empty() && changed.size() == 1);

    // The same from type information: a record for class Actor, for its main table and for a second one.
    const auto record = [&](uint32_t at, uint32_t part, uint32_t self) {
        const uint32_t values[] = { 1, part, 0, 0x2900, 0, self };
        std::memcpy(&image[at], values, sizeof values);
    };
    record(0x2940, 0, 0x2940);
    record(0x2960, 0x48, 0x2960);
    record(0x2980, 0, 0x1234);                         // looks similar, but doesn't point to itself
    std::memcpy(&image[0x2910], ".?AVActor@@", 12);
    const uint64_t pointers[] = { base + 0x2940, base + 0x1000, base + 0x2960, base + 0x1200, base + 0x2980, base + 0x1000 };
    std::memcpy(&image[0x2A00], pointers, sizeof pointers);
    std::vector<ClassTable> typed = ParseTables("2A18\tActor (as ActorState)\n2A28\tOther\n");
    const auto name = [](const std::string& s) { return s == "??_7Actor@@6B@" ? std::string("Actor") : std::string("?"); };
    AddTablesFromTypes(image.data(), image.size(), base, 0x2800, 0x3000, name, typed);
    CHECK_EQUAL(typed.size(), 3u);
    CHECK_EQUAL(typed.at(0).name, "Actor");
    CHECK_EQUAL(typed.at(0).offset, 0x2A08u);
    CHECK_EQUAL(typed.at(1).name, "Actor (as ActorState)");
    CHECK_EQUAL(typed.at(2).name, "Other");
    typed.clear();
    AddTablesFromTypes(image.data(), image.size(), base, 0, 0xFFFFFFFF, name, typed);
    CHECK_EQUAL(typed.size(), 2u);
    CHECK_EQUAL(typed.at(1).name, "Actor (part at +48)");

    std::string reason;
    CHECK(CanDetour(&image[0x1000], 14, reason));
    CHECK(!CanDetour(&image[0x1000], 4, reason));
    const uint8_t loop[] = { 0xFF, 0xC1, 0xFF, 0xC9, 0x90, 0x90, 0x75, 0xFA, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC };
    CHECK(!CanDetour(loop, 9, reason));                // jnz back to offset 2
}

static void TestPerformance()
{
    PerfRecording r;
    r.title = "test";
    const auto frame = [](int i) {
        PerfFrame f;
        f.time = i / 50.0;
        f.ms = 20;
        f.cost[StFrame] = { 8, 0, 1 }, f.cost[StDrawWorld] = { 6, 0, 1 }, f.cost[StWorkers] = { 6, 0, 2 }, f.cost[StActor] = { 0, 9, 10 };
        return f;
    };
    for (int i = 0; i < 1000; ++i) {
        PerfFrame f = frame(i);
        if (i == 500)                                  // the main thread waits while another one attaches cells
            f.ms += 60, f.cost[StWorkers].ms += 60, f.cost[StAttach] = { 0, 55, 1 }, f.shaders = true;
        if (i == 600)
            f.ms += 40, f.cost[StPipItem] = { 38, 0, 200 }, f.menu = true;
        if (i == 700)                                  // busy threads that aren't to blame
            f.ms += 100, f.cost[StPresent] = { 100, 0, 1 }, f.cost[StActor].elsewhere += 90;
        if (i == 800)
            f.ms += 9;                                 // longer, but no stutter
        if (i == 900)
            f.ms = 4000, f.cost[StLoading].calls = 30; // a loading screen
        if (i == 950)
            f.ms = 700, f.ignore = true;
        Stutter* s = r.Add(f);
        CHECK_EQUAL(s != nullptr, i == 500 || i == 600 || i == 700);
        if (i == 500 && s) {
            CHECK_EQUAL(s->cause, static_cast<int>(StAttach));
            CHECK(s->elsewhere);
            s->place = { true, false, 0xABCD, 1, 2, 3 };
        }
        if (i == 700 && s)
            CHECK_EQUAL(s->cause, static_cast<int>(StPresent));
    }
    CHECK_EQUAL(r.Seen(), 1000u);
    CHECK_EQUAL(r.Frames(), 998u);
    CHECK_EQUAL(r.StutterCount(), 3);
    CHECK_EQUAL(r.LoadingSeconds(), 4.0);
    CHECK_EQUAL(r.Percentile(0.5), 20.f);
    CHECK_EQUAL(r.Percentile(1), 120.f);
    CHECK(r.AverageFps() > 48 && r.AverageFps() < 50);
    CHECK(r.LowFps(0.001) < 9);
    const auto causes = r.Causes();
    CHECK_EQUAL(causes.size(), 3u);
    CHECK_EQUAL(causes[0].stage, static_cast<int>(StPresent));
    CHECK_EQUAL(causes[0].lost, 100.0);
    CHECK(r.Average(StActor).elsewhere > 8.9f && r.Average(StActor).elsewhere < 9.2f);
    CHECK_EQUAL(r.Average(StActor).calls, 1000u);
    PerfRecording gap;                                 // time that no timer saw
    for (int i = 0; i < 100; ++i) {
        PerfFrame f = frame(i);
        if (i >= 80)
            f.ms += 200, f.cost[StScripts].ms = 0.1f;
        if (i == 90)
            f.cost[StAttach].elsewhere = 190;
        if (Stutter* s = gap.Add(f))
            CHECK_EQUAL(s->cause, static_cast<int>(i == 90 ? StAttach : StOutside));
        if (i == 90)
            CHECK_EQUAL(gap.StutterCount(), 11);
    }
    const std::string report = r.Report();
    CHECK(report.find("0:10\t80.0 ms instead of 20.0\tAdding and removing cells around you (other thread), new shader\tcell 0000ABCD at 1, 2, 3") != std::string::npos);
    CHECK(report.find("Pip-Boy: rebuilding an item, in a menu") != std::string::npos);

    PerfRecording many;                                // keeps the longest ones when there are too many
    for (int i = 0; i < 40000; ++i) {
        PerfFrame f = frame(i);
        if (i % 40 == 39)
            f.ms = 100 + static_cast<float>(i) / 100;
        many.Add(f);
    }
    CHECK(many.StutterCount() > 900);
    CHECK_EQUAL(many.Stutters().size(), PerfRecording::kMaxStutters);
    float shortest = 1e9f;
    for (const Stutter& s : many.Stutters())
        shortest = std::min(shortest, s.frame.ms);
    CHECK(shortest > 300);
    CHECK(PerfRecording().Report().find("Nothing was recorded") != std::string::npos);
}

// A whole speed test at about 60 fps, with noise, a slow drift and a stutter now and then.
static SpeedTest RunSpeedTest(std::mt19937& random, float effect, bool capped)
{
    std::normal_distribution<float> noise(0, 1.2f), blockNoise(0, 0.15f);
    SpeedTest t;
    t.setting = "bTest:Display", t.first = "1", t.second = "0", t.date = "today";
    t.readers = t.readersWatched = 1, t.readerCalls = 5;
    float mood = 0, drift = 0;
    for (int i = 0; !t.Done() && i < 200000; ++i) {
        if (i % 60 == 0)
            mood = blockNoise(random);
        drift += 0.0003f;                      // 1.5 ms over the test, seven times the effect looked for
        PerfFrame f;
        f.cost[StDrawWorld].ms = std::max(1.f, 8 + mood + drift + noise(random) + (t.Second() ? effect : 0));
        f.cost[StPresent].ms = capped ? std::max(0.f, 16.67f - f.cost[StDrawWorld].ms) : 6.f;
        f.ms = f.cost[StDrawWorld].ms + f.cost[StPresent].ms;
        if (i % 500 == 250)
            f.ms += 90, f.cost[StAttach].ms = 90;
        if (i % 1000 == 100)
            f.menu = true, f.ms = 500;         // paused: doesn't count
        const bool second = t.Second();
        CHECK_EQUAL(t.Add(f), t.Done() || t.Second() != second);
    }
    CHECK(t.Done());
    return t;
}

static void TestSpeedTest()
{
    int seconds = 0;
    for (int b = 0; b < SpeedTest::kBlocks; b += 2) {
        CHECK(SpeedTest::UsesSecond(b) != SpeedTest::UsesSecond(b + 1));
        seconds += SpeedTest::UsesSecond(b);
    }
    CHECK_EQUAL(seconds, SpeedTest::kPairs / 2);
    CHECK(!SpeedTest::UsesSecond(0));          // starts with the value that is in use

    std::mt19937 random(4);
    int wrong = 0, wrongParts = 0, found = 0;
    constexpr int kRuns = 200;
    for (int i = 0; i < kRuns; ++i) {
        const SpeedTest nothing = RunSpeedTest(random, 0, false);
        wrong += nothing.Verdict().find("No real difference") == std::string::npos;
        wrongParts += static_cast<int>(nothing.Parts().size());
        const SpeedTest half = RunSpeedTest(random, -0.5f, false);
        found += half.Verdict().find("0 is faster") != std::string::npos;
        CHECK(half.FrameTime().change < -0.2 && half.FrameTime().change > -0.8);
    }
    std::printf("speed tests without any effect: %d of %d called one, %d parts; with 0.5 ms: %d of %d found\n", wrong, kRuns, wrongParts, found, kRuns);
    CHECK(wrong <= kRuns * 8 / 100);
    CHECK(wrongParts <= 3);
    CHECK(found >= kRuns * 95 / 100);

    SpeedTest capped = RunSpeedTest(random, -2, true);
    CHECK(capped.Verdict().find("No real difference in frame rate") != std::string::npos);
    CHECK(capped.Verdict().find("less per frame with 0") != std::string::npos);
    CHECK(capped.Verdict().find("Turn off V-Sync") != std::string::npos);
    CHECK(!capped.Parts().empty() && capped.Report().find("Drawing the world and menus") != std::string::npos);
    CHECK_EQUAL(capped.Progress(), 1.0);
    capped.readerCalls = 0;
    CHECK(capped.Verdict().find("didn't look at this setting") != std::string::npos);
    CHECK(SpeedTest().Verdict().find("stopped") != std::string::npos);
}

static void TestHistory()
{
    HistoryRow a{ "2026-12-30 20:00:00", 600, 58.1f, 40, 16.7f, 12, 210, 900.5, "" }, b = a;
    b.title = "2026-12-30 21:00:00", b.changes = "fA:B 1 > 2; iC:D 3 > 4";
    const auto rows = ParseHistory(FormatHistory({ a, b }));
    CHECK_EQUAL(rows.size(), 2u);
    CHECK_EQUAL(rows[0].title, a.title);
    CHECK_EQUAL(rows[0].changes, "");
    CHECK_EQUAL(rows[1].changes, b.changes);
    CHECK_EQUAL(rows[1].stutters, 12);
    CHECK_EQUAL(rows[1].plugins, 210);
    CHECK(ParseHistory("# x\nbroken\n\n").empty());
    CHECK_EQUAL(DescribeChanges("fA:B\t1\nsame:B\t5\ngone:B\t1\n", "fA:B\t2\nsame:B\t5\nnew:B\t1\n"), "fA:B 1 > 2");
    CHECK_EQUAL(DescribeChanges("a\t1\nb\t1\nc\t1\n", "a\t2\nb\t2\nc\t2\n", 1), "a 1 > 2; and 2 more");
    CHECK_EQUAL(DescribeChanges("", "a\t2\n"), "");
}

static void TestSync()
{
    CHECK_EQUAL((ScreenSync{ true, 144, 3 }).Limit(), 48.0);
    CHECK((ScreenSync{ true, 144, 3 }).Slow() && (ScreenSync{ true, 75, 2 }).Slow() && (ScreenSync{ true, 100, 2 }).Slow());
    CHECK(!(ScreenSync{ true, 60, 1 }).Slow() && !(ScreenSync{ true, 59.94, 1 }).Slow() && !(ScreenSync{ true, 240, 4 }).Slow() && !(ScreenSync{ true, 144, 0 }).Slow() && !ScreenSync{}.Slow());
    CHECK_EQUAL(DescribeSync({ true, 144, 3 }), "V-Sync holds the game at 48 fps. Your screen refreshes 144 times a second, and the game shows a new picture only on every third one. "
                                                "For 60 fps, set the screen to 120 Hz, or put iPresentInterval=0 under [Display] in Fallout4Prefs.ini and limit the frame rate to 60 in your graphics driver.");
    CHECK(DescribeSync({ true, 75, 2 }).find("37.5 fps") != std::string::npos && DescribeSync({ true, 75, 2 }).find("to 60 Hz") != std::string::npos);
    CHECK_EQUAL(DescribeSync({ true, 60, 1 }), "V-Sync holds the game at 60 fps.");
    CHECK(DescribeSync({ true, 144, 0 }).find("V-Sync is off") == 0);
    CHECK(DescribeSync({ true, 144, 3, true }).find("until you turn it back on") != std::string::npos);
}

static void TestBounds()
{
    std::vector<uint8_t> image(0x4000);
    const auto put = [&](size_t at, uint32_t n) { std::memcpy(&image[at], &n, 4); };
    put(0x3C, 0x100), put(0x100, 0x4550), put(0x118, 0x20B);
    put(0x100 + 24 + 112 + 24, 0x2000), put(0x100 + 24 + 112 + 28, 5 * 12);
    image[0x3010] = 4 << 3 | 1;                // belongs to the piece before it
    const uint32_t list[][3] = { { 0x1000, 0x1040, 0x3000 }, { 0x1040, 0x1080, 0x3010 }, { 0x1100, 0x1150, 0x3000 }, { 0x1300, 0x1310, 0x3010 }, { 0x1200, 0x1210, 0x3000 } };
    for (size_t i = 0; i < 5; ++i)
        for (size_t n = 0; n < 3; ++n)
            put(0x2000 + i * 12 + n * 4, list[i][n]);
    FunctionBounds b;
    b.Read(image.data(), image.size());
    CHECK_EQUAL(b.Count(), 3u);
    CHECK_EQUAL(b.At(0x1000), FunctionBounds::Start);
    CHECK_EQUAL(b.At(0x1040), FunctionBounds::Inside);
    CHECK_EQUAL(b.At(0x107F), FunctionBounds::Inside);
    CHECK_EQUAL(b.At(0x1080), FunctionBounds::Unlisted);
    CHECK_EQUAL(b.At(0x1200), FunctionBounds::Start);
    CHECK_EQUAL(b.At(0x1300), FunctionBounds::Unlisted);
    CHECK_EQUAL(b.At(0x500), FunctionBounds::Unlisted);
    put(0x100 + 24 + 112 + 28, 0x10000);       // a list that runs out of the image
    b.Read(image.data(), image.size());
    CHECK_EQUAL(b.Count(), 0u);
}

int main(int argc, char** argv)
{
    TestParser();
    TestValues();
    TestVerdicts();
    TestPluginList();
    TestCleaning();
    TestFunctions();
    TestPatches();
    TestPerformance();
    TestSpeedTest();
    TestHistory();
    TestBounds();
    TestSync();
    if (argc > 1) {                                    // the real data files
        FunctionDatabase functions;
        SettingDatabase settings;
        std::string error;
        CHECK(functions.Load(std::string(argv[1]) + "/fo4_functions.bin", error));
        CHECK(settings.Load(std::string(argv[1]) + "/fo4_settings.tsv"));
        CHECK_EQUAL(functions.Count(), 269826u);
        CHECK(settings.Find("iNumHWThreads", "General")->use == SettingUse::None);
        CHECK(settings.Find("bUseThreadedParticleSystem", "General")->use == SettingUse::None);
        for (const char* name : { "iSize W", "iSize H", "iLocation X", "iLocation Y", "bFull Screen", "bBorderless", "iPresentInterval", "fDirShadowDistance" })
            CHECK(settings.Find(name, "Display") != nullptr);
        CHECK(settings.Find("iPresentInterval", "Display")->startOnly && settings.Find("iPresentInterval", "Display")->prefs);
        CHECK(settings.Find("fDirShadowDistance", "Display")->startOnly);
        CHECK(!settings.Find("bVolumetricLightingEnable", "Display")->startOnly && !settings.Find("fUpdateBudgetMS", "Papyrus")->startOnly && !settings.Find("uGridsToLoad", "General")->startOnly);
        const Report popular = CheckInis({ { ParseIni("Fallout4Custom.ini", "[General]\niFPSClamp=60\n[Papyrus]\nfPostLoadUpdateTimeMS=2000\n[Display]\niLocation X=5\n"), IniRole::Custom },
                                           { ParseIni("Fallout4Prefs.ini", "[Display]\niPresentInterval=0\n"), IniRole::Prefs } }, settings);
        CHECK_EQUAL(popular.findings.size(), 4u);
        CHECK_EQUAL(popular.findings.at(0).headline, "Not a frame limit");
        CHECK(popular.findings.at(0).verdict == Verdict::Problem);
        CHECK(popular.findings.at(1).verdict == Verdict::Works && popular.findings.at(1).detail.find("1.5 seconds longer") != std::string::npos);
        CHECK(popular.findings.at(2).verdict == Verdict::Works && popular.findings.at(2).detail.find("writes this line itself") != std::string::npos);
        CHECK(popular.findings.at(3).verdict == Verdict::Works && popular.findings.at(3).detail.find("48 on 144 Hz") != std::string::npos);
        for (const SettingInfo& s : settings.All())
            for (const uint32_t reader : s.readers)
                CHECK(functions.Find(reader) != FunctionDatabase::npos);
        for (const Stage& s : kStages) {
            if (!s.offset)
                continue;
            const uint32_t f = functions.Find(s.offset);
            CHECK(f != FunctionDatabase::npos);
            CHECK_EQUAL(functions.Offset(f), s.offset);
            CHECK_EQUAL(functions.Size(f), s.size);
        }
        CHECK_EQUAL(functions.Name(functions.Search("Main::OnIdle", 5).at(0)), "Main::OnIdle()");
    }
    return Finish();
}
