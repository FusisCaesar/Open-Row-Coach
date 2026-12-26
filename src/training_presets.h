#pragma once

#include "training_types.h"

// Built-in exercises and programs. They are templates: the editor copies one into a new library
// exercise or program, so changing a copy never touches the preset, and presets are not stored.
// Names are plain data that the copy keeps; the UI translates the headings around them.
namespace training {
namespace presets {

constexpr int EXERCISE_COUNT = 5;
constexpr int PROGRAM_COUNT = 3;

constexpr Goal goal(Metric m, int lo, int hi) { return Goal{m, (int16_t)lo, (int16_t)hi}; }

inline Exercise makeExercise(const char* name, LengthType type, uint32_t length, Goal primary,
                             Goal secondary = Goal{}) {
    Exercise e;
    setName(e.name, name);
    e.type = type;
    e.length = length;
    e.primary = primary;
    e.secondary = secondary;
    return e;
}

// 0 500 m at pace        metres, split target
// 1 20 strokes at rate   strokes, rate target
// 2 5 min steady         time, rate target with a split guide
// 3 20 strokes hard      strokes, high rate
// 4 10 strokes easy      strokes, low rate (a measured exercise, not rest)
// An out-of-range index gives an empty exercise that does not validate.
inline Exercise exercise(int index) {
    switch (index) {
        case 0: return makeExercise("500 m pace", LengthType::Metres, 500, goal(Metric::Split500, 1200, 1250));
        case 1: return makeExercise("20 strokes rate", LengthType::Strokes, 20, goal(Metric::Rate, 240, 260));
        case 2:
            return makeExercise("5 min steady", LengthType::Seconds, 300, goal(Metric::Rate, 200, 220),
                                goal(Metric::Split500, 1300, 1400));
        case 3: return makeExercise("20 strokes hard", LengthType::Strokes, 20, goal(Metric::Rate, 280, 320));
        case 4: return makeExercise("10 strokes easy", LengthType::Strokes, 10, goal(Metric::Rate, 160, 200));
        default: return Exercise{};
    }
}

// 0 Mixed example: 5 lead-in -> 3 x 500 m, 90 s between -> 2 min recovery ->
//                  4 x (20 strokes hard + 10 strokes easy). 11 scored efforts.
// 1 3 x 500 m:     3 x 500 m with 90 s between.
// 2 4 x 5 min:     4 x 5 min steady with 2 min between.
// An out-of-range index gives an empty program that does not validate.
inline Program program(int index) {
    Program p;
    switch (index) {
        case 0: {
            setName(p.name, "Mixed example");
            p.leadIn = 5;
            insertStep(p, 0, exercise(0));
            p.steps[0].repeats = 3;
            p.steps[0].betweenRepeatsS = 90;
            p.steps[0].afterS = 120;
            insertStep(p, 1, exercise(3));
            insertStep(p, 2, exercise(4));
            groupSteps(p, 1, 2, 4);
            normalizeProgram(p);
            break;
        }
        case 1: {
            setName(p.name, "3 x 500 m");
            insertStep(p, 0, exercise(0));
            p.steps[0].repeats = 3;
            p.steps[0].betweenRepeatsS = 90;
            break;
        }
        case 2: {
            setName(p.name, "4 x 5 min");
            insertStep(p, 0, exercise(2));
            p.steps[0].repeats = 4;
            p.steps[0].betweenRepeatsS = 120;
            break;
        }
        default: break;
    }
    return p;
}

}  // namespace presets
}  // namespace training
