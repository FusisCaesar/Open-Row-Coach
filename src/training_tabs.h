#pragma once

// Tab rules of the Training screens, kept free of drawing so the host tests can check them.
// The menu has four tabs; the exercise editor has three, plus Repeats for a step of a program.
namespace trainingui {
namespace tabs {

enum MenuTab { MenuPrograms = 0, MenuExercises = 1, MenuHistory = 2, MenuNew = 3, MENU_TABS = 4 };
enum EditorTab { EditLength = 0, EditGoal = 1, EditSecondary = 2, EditRepeats = 3 };

// A step inside a program also sets its repeats and recovery; a library exercise does not.
constexpr int editorTabs(bool stepOfProgram) { return stepOfProgram ? 4 : 3; }

constexpr int clampTab(int tab, int count) { return tab < 0 ? 0 : tab >= count ? count - 1 : tab; }

// Tabs share the width evenly. -1 when x is outside the bar.
constexpr int tabLeft(int i, int width, int count) { return i * width / count; }
constexpr int tabAt(int x, int width, int count) {
    if (count <= 0 || x < 0 || x >= width) return -1;
    int i = x * count / width;
    while (i + 1 < count && x >= tabLeft(i + 1, width, count)) ++i;
    while (i > 0 && x < tabLeft(i, width, count)) --i;
    return i;
}

// The menu tabs that list saved programs, saved exercises and the history of trainings.
constexpr bool listsPrograms(int menuTab) { return menuTab == MenuPrograms; }
constexpr bool listsExercises(int menuTab) { return menuTab == MenuExercises; }
constexpr bool listsHistory(int menuTab) { return menuTab == MenuHistory; }

}  // namespace tabs
}  // namespace trainingui
