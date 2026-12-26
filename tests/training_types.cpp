// Host test for the Training data model and presets. Build and run:
//   g++ -std=c++17 -Wall -Wextra -Isrc tests/training_types.cpp -o /tmp/training_types && /tmp/training_types
#include "../src/training_presets.h"
#include "stubs/check.h"

using namespace training;

static Exercise metres(const char* name, uint32_t m) {
    Exercise e;
    setName(e.name, name);
    e.type = LengthType::Metres;
    e.length = m;
    e.primary = {Metric::Split500, 1200, 1250};
    return e;
}

static Program oneStep(int repeats, int between) {
    Program p;
    setName(p.name, "t");
    insertStep(p, 0, metres("500", 500));
    p.steps[0].repeats = (uint8_t)repeats;
    p.steps[0].betweenRepeatsS = (uint16_t)between;
    return p;
}

static void exerciseValidation() {
    for (int i = 0; i < presets::EXERCISE_COUNT; i++) CHECK(validateExercise(presets::exercise(i)) == Err::Ok);
    CHECK(presets::exercise(0).type == LengthType::Metres);
    CHECK(presets::exercise(1).type == LengthType::Strokes);
    CHECK(presets::exercise(2).type == LengthType::Seconds);
    CHECK(presets::exercise(2).secondary.metric == Metric::Split500);
    CHECK(validateExercise(presets::exercise(99)) != Err::Ok);

    Exercise e = presets::exercise(0);
    e.length = 0;
    CHECK(validateExercise(e) == Err::BadLength);
    e.length = MAX_METRES + 1;
    CHECK(validateExercise(e) == Err::BadLength);
    e = presets::exercise(1);
    e.length = MAX_STROKES;
    CHECK(validateExercise(e) == Err::Ok);
    e.type = LengthType::None;
    CHECK(validateExercise(e) == Err::BadLength);

    e = presets::exercise(0);
    e.primary.lo = 1300;  // lo above hi
    CHECK(validateExercise(e) == Err::BadPrimary);
    e = presets::exercise(0);
    e.primary.metric = Metric::None;
    CHECK(validateExercise(e) == Err::BadPrimary);
    e = presets::exercise(0);
    e.primary = {Metric::HeartRate, 140, 160};
    CHECK(validateExercise(e) == Err::Ok);
    e.primary.hi = 400;
    CHECK(validateExercise(e) == Err::BadPrimary);

    e = presets::exercise(0);
    e.secondary = {Metric::Split500, 1200, 1250};  // same metric as primary
    CHECK(validateExercise(e) == Err::BadSecondary);
    e.secondary = {Metric::MetresPerStroke, 90, 100};
    CHECK(validateExercise(e) == Err::Ok);
    e.secondary = {Metric::None, 5, 0};
    CHECK(validateExercise(e) == Err::BadSecondary);

    char bad[NAME_LEN] = {};
    Exercise n = presets::exercise(0);
    memcpy(n.name, "   ", 4);
    CHECK(validateExercise(n) == Err::BadName);
    n.name[0] = 0;
    CHECK(validateExercise(n) == Err::BadName);
    memcpy(bad, "a\x01", 3);
    CHECK(!validName(bad));
    memcpy(bad, "\xC3(", 3);
    CHECK(!validName(bad));
    CHECK(validName("Ro\xC3\xA9"));
    char out[NAME_LEN];
    setName(out, "  twenty-four-bytes-long-name-too-long  ");
    CHECK(strlen(out) == NAME_LEN - 1 && validName(out));
    setName(out, "aaaaaaaaaaaaaaaaaaaaaaa\xC3\xA9");  // the two-byte character would be cut: dropped whole
    CHECK(strlen(out) == 23 && validName(out));
}

static void exampleProgram() {
    Program p = presets::program(0);
    CHECK(validateProgram(p) == Err::Ok);
    CHECK(p.leadIn == 5);
    CHECK(p.stepCount == 3 && p.groupCount == 1);
    CHECK(countEfforts(p) == 11);
    CHECK(p.steps[0].exercise.type == LengthType::Metres && p.steps[0].repeats == 3);
    CHECK(p.steps[0].betweenRepeatsS == 90 && p.steps[0].afterS == 120);
    CHECK(p.steps[1].group == 1 && p.steps[2].group == 1 && p.groups[0].repeats == 4);
    CHECK(p.steps[1].exercise.length == 20 && p.steps[2].exercise.length == 10);
    CHECK(p.steps[1].exercise.type == LengthType::Strokes && p.steps[2].exercise.type == LengthType::Strokes);

    PlannedEffort plan_[MAX_EFFORTS];
    int n = plan(p, plan_, MAX_EFFORTS);
    CHECK(n == 11);
    CHECK(plan_[0].step == 0 && plan_[0].repeat == 1 && plan_[0].recovery == Recovery::BetweenRepeats && plan_[0].recoveryS == 90);
    CHECK(plan_[1].recovery == Recovery::BetweenRepeats && plan_[1].recoveryS == 90);
    CHECK(plan_[2].repeat == 3 && plan_[2].recovery == Recovery::BeforeNextStep && plan_[2].recoveryS == 120);
    CHECK(plan_[3].step == 1 && plan_[3].groupRepeat == 1 && plan_[3].groupRepeats == 4);
    CHECK(plan_[3].recovery == Recovery::BeforeNextStep && plan_[3].recoveryS == 0);
    CHECK(plan_[4].step == 2 && plan_[4].recovery == Recovery::BetweenRepeats && plan_[4].recoveryS == 0);
    CHECK(plan_[5].step == 1 && plan_[5].groupRepeat == 2);
    CHECK(plan_[9].step == 1 && plan_[9].groupRepeat == 4);
    CHECK(plan_[10].step == 2 && plan_[10].groupRepeat == 4);
    CHECK(plan_[10].recovery == Recovery::None && plan_[10].recoveryS == 0);
    int withRest = 0;
    for (int i = 0; i < n; i++)
        if (plan_[i].recoveryS > 0) withRest++;
    CHECK(withRest == 3);  // 2 x 90 s and 120 s; nothing after the last effort

    CHECK(plan(p, plan_, 10) == -1);

    for (int i = 0; i < presets::PROGRAM_COUNT; i++) CHECK(validateProgram(presets::program(i)) == Err::Ok);
    CHECK(countEfforts(presets::program(1)) == 3);
    CHECK(countEfforts(presets::program(2)) == 4);
    CHECK(validateProgram(presets::program(99)) != Err::Ok);
}

static void recoveryRules() {
    // No automatic rest after the final effort, and one that was set is refused or cleared.
    Program p = oneStep(3, 60);
    CHECK(validateProgram(p) == Err::Ok);
    p.steps[0].afterS = 30;
    CHECK(validateProgram(p) == Err::IgnoredRest);
    normalizeProgram(p);
    CHECK(p.steps[0].afterS == 0 && validateProgram(p) == Err::Ok);
    PlannedEffort pl[8];
    CHECK(plan(p, pl, 8) == 3 && pl[2].recovery == Recovery::None && pl[1].recoveryS == 60);

    // Between-repeats recovery on a single repeat can never play.
    p = oneStep(1, 0);
    p.steps[0].betweenRepeatsS = 45;
    CHECK(validateProgram(p) == Err::IgnoredRest);

    // Zero recovery is allowed and switches at once.
    p = oneStep(2, 0);
    CHECK(validateProgram(p) == Err::Ok);
    CHECK(plan(p, pl, 8) == 2 && pl[0].recovery == Recovery::BetweenRepeats && pl[0].recoveryS == 0);

    p = oneStep(2, MAX_REST_S + 1);
    CHECK(validateProgram(p) == Err::BadRest);
    p = oneStep(MAX_REPEATS + 1, 0);
    CHECK(validateProgram(p) == Err::BadRepeats);
    p = oneStep(2, 10);
    p.leadIn = 4;
    CHECK(validateProgram(p) == Err::BadLeadIn);
    for (int lead : LEAD_IN_CHOICES) {
        p.leadIn = (uint8_t)lead;
        CHECK(validateProgram(p) == Err::Ok);
    }
    p = Program{};
    setName(p.name, "empty");
    CHECK(validateProgram(p) == Err::NoSteps);

    // Group afterS applies when the group is followed by another step; none when it ends the program.
    p = presets::program(0);
    p.groups[0].afterS = 20;
    CHECK(validateProgram(p) == Err::IgnoredRest);
    insertStep(p, 3, presets::exercise(1));  // after the group, ungrouped
    p.groups[0].afterS = 20;
    CHECK(validateProgram(p) == Err::Ok);
    CHECK(countEfforts(p) == 12);
    PlannedEffort big[MAX_EFFORTS];
    int n = plan(p, big, MAX_EFFORTS);
    CHECK(n == 12 && big[10].recovery == Recovery::BeforeNextStep && big[10].recoveryS == 20);
    CHECK(big[11].step == 3 && big[11].recovery == Recovery::None);

    // Too many efforts.
    p = oneStep(MAX_REPEATS, 0);
    insertStep(p, 1, presets::exercise(0));
    p.steps[1].repeats = MAX_REPEATS;
    insertStep(p, 2, presets::exercise(1));
    p.steps[2].repeats = MAX_REPEATS;
    insertStep(p, 3, presets::exercise(3));
    p.steps[3].repeats = MAX_REPEATS;
    insertStep(p, 4, presets::exercise(4));
    p.steps[4].repeats = 1;
    CHECK(countEfforts(p) == 201);
    CHECK(validateProgram(p) == Err::TooManyEfforts);
}

static void groupRules() {
    Program p = presets::program(0);
    p.groups[0].repeats = MAX_REPEATS + 1;
    CHECK(validateProgram(p) == Err::BadRepeats);
    p = presets::program(0);
    p.steps[0].group = 1;
    p.steps[1].group = 0;  // group 1 split by an ungrouped step
    CHECK(validateProgram(p) == Err::BadGroup);
    p = presets::program(0);
    p.groupCount = 2;
    CHECK(validateProgram(p) == Err::BadGroup);
    p = presets::program(0);
    p.steps[1].group = 3;
    CHECK(validateProgram(p) == Err::BadGroup);
}

static void editing() {
    Program p;
    setName(p.name, "edit");
    CHECK(insertStep(p, 0, presets::exercise(0)));
    CHECK(insertStep(p, 1, presets::exercise(1)));
    CHECK(insertStep(p, 2, presets::exercise(2)));
    CHECK(p.stepCount == 3);
    CHECK(!insertStep(p, 5, presets::exercise(0)) && !insertStep(p, -1, presets::exercise(0)));

    // Steps hold copies: changing the source exercise afterwards never changes the program.
    Exercise src = presets::exercise(0);
    Program q;
    setName(q.name, "copy");
    insertStep(q, 0, src);
    src.length = 1000;
    CHECK(q.steps[0].exercise.length == 500);

    CHECK(moveStep(p, 0, 1));
    CHECK(p.steps[0].exercise.type == LengthType::Strokes && p.steps[1].exercise.type == LengthType::Metres);
    CHECK(!moveStep(p, 0, -1) && !moveStep(p, 2, 1) && !moveStep(p, 0, 2));
    CHECK(duplicateStep(p, 1));
    CHECK(p.stepCount == 4 && p.steps[2].exercise.length == 500);
    p.steps[2].exercise.length = 750;  // a duplicate is independent
    CHECK(p.steps[1].exercise.length == 500);
    CHECK(removeStep(p, 2));
    CHECK(p.stepCount == 3 && !removeStep(p, 3));

    // Grouping: join steps 0 and 1, then dissolve.
    CHECK(groupSteps(p, 0, 2, 3));
    CHECK(p.groupCount == 1 && p.steps[0].group == 1 && p.steps[1].group == 1 && p.steps[2].group == 0);
    CHECK(!groupSteps(p, 0, 2, 2));  // already grouped
    CHECK(!groupSteps(p, 2, 2, 2));  // past the end
    CHECK(!groupSteps(p, 2, 1, 0));  // zero repeats
    CHECK(countEfforts(p) == 3 * 2 + 1);
    p.steps[1].afterS = 30;  // last step of a group: not allowed
    CHECK(validateProgram(p) == Err::IgnoredRest);
    normalizeProgram(p);
    CHECK(validateProgram(p) == Err::Ok);
    CHECK(ungroup(p, 1) && p.groupCount == 0 && p.steps[0].group == 0 && !ungroup(p, 1));
    CHECK(countEfforts(p) == 3);

    // A step moved across a group edge joins that group; groups stay contiguous.
    CHECK(groupSteps(p, 1, 2, 2));
    CHECK(moveStep(p, 0, 1));
    CHECK(p.steps[0].group == 0 && p.steps[1].group == 1 && p.steps[2].group == 1);
    CHECK(validateProgram(p) == Err::Ok);

    // Removing the last step of a group removes the group.
    CHECK(removeStep(p, 2));
    CHECK(p.groupCount == 1);
    CHECK(removeStep(p, 1));
    CHECK(p.groupCount == 0 && p.stepCount == 1);

    // Group limits.
    Program g;
    setName(g.name, "groups");
    for (int i = 0; i < MAX_GROUPS; i++) insertStep(g, g.stepCount, presets::exercise(0));
    for (int i = 0; i < MAX_GROUPS; i++) CHECK(groupSteps(g, i, 1, 2));
    CHECK(g.groupCount == MAX_GROUPS && validateProgram(g) == Err::Ok);
    insertStep(g, g.stepCount, presets::exercise(0));
    CHECK(!groupSteps(g, g.stepCount - 1, 1, 2));

    // Step limit.
    Program s;
    setName(s.name, "steps");
    for (int i = 0; i < MAX_STEPS; i++) CHECK(insertStep(s, i, presets::exercise(i % 5)));
    CHECK(!insertStep(s, 0, presets::exercise(0)) && !duplicateStep(s, 0));
    CHECK(validateProgram(s) == Err::Ok);

    // Inserting inside a group joins it.
    Program h = presets::program(0);
    CHECK(insertStep(h, 2, presets::exercise(1)));
    CHECK(h.steps[2].group == 1 && validateProgram(h) == Err::Ok);

    Program one = singleProgram(presets::exercise(1), 3);
    CHECK(validateProgram(one) == Err::Ok && one.leadIn == 3 && countEfforts(one) == 1);
    CHECK(strcmp(one.name, "20 strokes rate") == 0);
}

int main() {
    exerciseValidation();
    exampleProgram();
    recoveryRules();
    groupRules();
    editing();
    return TEST_DONE();
}
