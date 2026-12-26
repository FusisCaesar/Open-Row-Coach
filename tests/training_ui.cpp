// Host test for the Training screens' text and guidance rules. Build and run:
//   g++ -std=c++17 -Wall -Wextra -Werror -Isrc tests/training_ui.cpp -o /tmp/training_ui && /tmp/training_ui
#include <string.h>

#include "../src/training_format.h"
#include "../src/training_presets.h"
#include "../src/training_tabs.h"
#include "stubs/check.h"

using namespace training;
using namespace training::fmt;

static bool is(const char* got, const char* want) {
    if (strcmp(got, want) == 0) return true;
    printf("  got \"%s\", want \"%s\"\n", got, want);
    return false;
}

static void numbers() {
    char b[48];
    splitText(b, sizeof(b), 1200, false);
    CHECK(is(b, "2:00"));
    splitText(b, sizeof(b), 1285, false);
    CHECK(is(b, "2:08.5"));
    splitText(b, sizeof(b), 1200, true);
    CHECK(is(b, "2:00.0"));
    splitText(b, sizeof(b), 999999, false);
    CHECK(is(b, "99:59.9"));
    rangeText(b, sizeof(b), Metric::Split500, 1200, 1250);
    CHECK(is(b, "2:00-2:05"));
    rangeText(b, sizeof(b), Metric::Rate, 240, 260);
    CHECK(is(b, "24-26"));
    rangeText(b, sizeof(b), Metric::Rate, 245, 265);
    CHECK(is(b, "24.5-26.5"));
    rangeText(b, sizeof(b), Metric::HeartRate, 150, 160);
    CHECK(is(b, "150-160"));
    rangeText(b, sizeof(b), Metric::MetresPerStroke, 95, 95);
    CHECK(is(b, "9.5"));
    lengthText(b, sizeof(b), LengthType::Metres, 500, "strokes");
    CHECK(is(b, "500 m"));
    lengthText(b, sizeof(b), LengthType::Strokes, 20, "slagen");
    CHECK(is(b, "20 slagen"));
    lengthText(b, sizeof(b), LengthType::Seconds, 300, "strokes");
    CHECK(is(b, "5:00"));
    clockText(b, sizeof(b), 3725);
    CHECK(is(b, "1:02:05"));
    restText(b, sizeof(b), 90);
    CHECK(is(b, "90 s"));
    restText(b, sizeof(b), 120);
    CHECK(is(b, "2:00"));
    CHECK(remainingWhole(LengthType::Metres, 311.2) == 312);
    CHECK(remainingWhole(LengthType::Seconds, 0.2) == 1);
    CHECK(remainingWhole(LengthType::Metres, -1) == 0);
}

// The example in the plan: 2:08 /500 m against 2:00-2:05 means speed up.
static void guidance() {
    Goal split{Metric::Split500, 1200, 1250};
    CHECK(judge(split, 1280) == Judge::TooHigh);
    CHECK(cue(Metric::Split500, judge(split, 1280)) == Cue::SpeedUp);
    CHECK(cue(Metric::Split500, judge(split, 1150)) == Cue::EaseOff);
    CHECK(cue(Metric::Split500, judge(split, 1200)) == Cue::InRange);
    CHECK(cue(Metric::Split500, judge(split, 1250)) == Cue::InRange);
    CHECK(judge(split, 0) == Judge::NoData);
    CHECK(cue(Metric::Split500, judge(split, 0)) == Cue::None);

    Goal rate{Metric::Rate, 240, 260};
    CHECK(cue(Metric::Rate, judge(rate, 230)) == Cue::RaiseRate);
    CHECK(cue(Metric::Rate, judge(rate, 270)) == Cue::LowerRate);
    Goal mps{Metric::MetresPerStroke, 90, 110};
    CHECK(cue(Metric::MetresPerStroke, judge(mps, 80)) == Cue::LengthenStroke);
    CHECK(cue(Metric::MetresPerStroke, judge(mps, 120)) == Cue::ShortenStroke);
    Goal hr{Metric::HeartRate, 140, 160};
    CHECK(cue(Metric::HeartRate, judge(hr, 130)) == Cue::PushHarder);
    CHECK(cue(Metric::HeartRate, judge(hr, 170)) == Cue::EaseOff);

    CHECK(liveValue(Metric::Split500, 128.0f, 0, 0, 0) == 1280);
    CHECK(liveValue(Metric::Split500, 0, 24, 0, 0) == 0);
    CHECK(liveValue(Metric::Rate, 0, 24.6f, 0, 0) == 246);
    CHECK(liveValue(Metric::MetresPerStroke, 0, 0, 9.5f, 0) == 95);
    CHECK(liveValue(Metric::HeartRate, 0, 0, 0, 151) == 151);
    CHECK(liveValue(Metric::HeartRate, 0, 0, 0, 0) == 0);
}

static void results() {
    const Words en{"avg", "in range", "no data"};
    GoalResult g;
    g.metric = Metric::Rate;
    g.lo = 240;
    g.hi = 260;
    g.available = true;
    g.average = 251;
    g.percentInRange = 85;
    char b[96];
    resultLine(b, sizeof(b), g, en);
    CHECK(is(b, "24-26 spm | 25.1 avg | 85% in range"));
    g.available = false;
    resultLine(b, sizeof(b), g, en);
    CHECK(is(b, "24-26 spm | no data"));
    GoalResult s;
    s.metric = Metric::Split500;
    s.lo = 1200;
    s.hi = 1250;
    s.available = true;
    s.average = 1233;
    s.percentInRange = 100;
    resultLine(b, sizeof(b), s, Words{"gem.", "in bereik", "geen data"});
    CHECK(is(b, "2:00-2:05 /500 m | 2:03.3 gem. | 100% in bereik"));
}

// The example program is what the preview screen lists.
static void example() {
    Program p = presets::program(0);
    CHECK(validateProgram(p) == Err::Ok);
    CHECK(countEfforts(p) == 11);
    CHECK(p.leadIn == 5);
}

static void tabBars() {
    using namespace trainingui::tabs;
    static_assert(MENU_TABS == 4, "Programs, Exercises, History, New");
    CHECK(editorTabs(false) == 3);  // Length, Goal, Secondary goal
    CHECK(editorTabs(true) == 4);   // and Repeats for a step of a program
    CHECK(clampTab(-1, 3) == 0);
    CHECK(clampTab(3, 3) == 2);
    CHECK(clampTab(3, 4) == 3);
    CHECK(clampTab(1, 3) == 1);

    // The tabs share the full width without gaps, in order, for every count and width.
    const int widths[] = {1280, 1279, 1024};
    for (int width : widths)
        for (int count = 3; count <= 4; count++) {
            CHECK(tabLeft(0, width, count) == 0);
            CHECK(tabLeft(count, width, count) == width);
            for (int i = 0; i < count; i++) {
                int left = tabLeft(i, width, count), right = tabLeft(i + 1, width, count);
                CHECK(right > left);
                CHECK(tabAt(left, width, count) == i);
                CHECK(tabAt(right - 1, width, count) == i);
            }
            CHECK(tabAt(-1, width, count) == -1);
            CHECK(tabAt(width, width, count) == -1);
        }

    // Each saved list is on one menu tab only; New lists nothing.
    CHECK(listsPrograms(MenuPrograms) && !listsExercises(MenuPrograms) && !listsHistory(MenuPrograms));
    CHECK(listsExercises(MenuExercises) && !listsPrograms(MenuExercises) && !listsHistory(MenuExercises));
    CHECK(listsHistory(MenuHistory) && !listsPrograms(MenuHistory) && !listsExercises(MenuHistory));
    CHECK(!listsPrograms(MenuNew) && !listsExercises(MenuNew) && !listsHistory(MenuNew));
    for (int i = 0; i < MENU_TABS; i++) CHECK(tabAt(tabLeft(i, 1280, MENU_TABS), 1280, MENU_TABS) == i);
    CHECK(tabLeft(1, 1280, MENU_TABS) - tabLeft(0, 1280, MENU_TABS) >= 240);  // wide touch targets

    // A touch target of at least 120 px wide even in the narrowest bar.
    CHECK(tabLeft(1, 1280, 4) - tabLeft(0, 1280, 4) >= 120);
}

int main() {
    numbers();
    guidance();
    results();
    example();
    tabBars();
    return TEST_DONE();
}
