#pragma once

#include <initializer_list>
#include "oar_assignments.h"

namespace oars {

// The cox never counts as a numbered seat. Boats with the same rowing
// positions share their sensors, regardless of hull or cox.
struct Boat {
    const char* code;
    const char* name;
    uint8_t seats;
    bool sculling;
    bool cox = false;

    constexpr int layout() const {
        return sculling || !seats ? seats : seats == 2 ? 6 : seats == 4 ? 7 : 8;
    }
    constexpr Side blade(int seat, bool reverse) const {
        return (seat % 2 == 0) != reverse ? Side::Starboard : Side::Port;
    }
    constexpr int positions() const { return seats * (sculling ? 2 : 1); }
    constexpr int seatAt(int n) const { return sculling ? n/2 : n; }
    constexpr Side bladeAt(int n, bool reverse) const {
        return sculling ? (n%2 ? Side::Starboard : Side::Port) : blade(n, reverse);
    }
    constexpr bool accepts(int seat, Side side) const {
        return seat >= 0 && seat < seats && sculling == (side != Side::Single);
    }
    constexpr bool fits(const Assignments& map) const {
        for (int i = 0; i < MAX_SENSORS; ++i)
            if (map.slots[i].id && !accepts(map.slots[i].seat, map.side(i))) return false;
        return true;
    }
};

// Index is stored in fleet1. Append new types rather than renumbering them.
inline constexpr Boat BOATS[] = {
    {"", "Custom", 0, false},
    {"1x", "Single", 1, true}, {"2x", "Double", 2, true}, {"3x", "Triple", 3, true},
    {"4x", "Quad", 4, true}, {"4x+", "Coxed quad", 4, true, true},
    {"C1x", "Single", 1, true}, {"C2x", "Double", 2, true}, {"C2x+", "Coxed double", 2, true, true},
    {"C3x", "Triple", 3, true}, {"C4x", "Quad", 4, true}, {"C4x+", "Coxed quad", 4, true, true},
    {"C5x", "Five", 5, true}, {"Werrie", "Coxed double", 2, true, true},
    {"2-", "Pair", 2, false}, {"4-", "Four", 4, false}, {"4+", "Coxed four", 4, false, true},
    {"8+", "Eight", 8, false, true}, {"C2+", "Coxed pair", 2, false, true},
    {"C4-", "Four", 4, false}, {"C4+", "Coxed four", 4, false, true},
};
constexpr int BOAT_COUNT = sizeof(BOATS) / sizeof(BOATS[0]);
constexpr int LAYOUT_COUNT = 9;

// A single preferences write commits the active boat and its assignments.
// Keep a separate custom layout for older, mixed sweep/sculling setups.
struct FleetV1 {
    Assignments layouts[LAYOUT_COUNT]{};
    uint8_t selected = 0;
    uint8_t reversed = 0;  // one bit per sweep layout

    constexpr const Boat& boat() const { return BOATS[selected]; }
    constexpr Assignments& current() { return layouts[boat().layout()]; }
    constexpr const Assignments& current() const { return layouts[boat().layout()]; }
    constexpr bool mirrored(const Boat& b) const {
        return !b.sculling && (reversed & (1 << (b.seats / 2)));
    }
    constexpr bool mirrored() const { return mirrored(boat()); }
    constexpr bool select(int index, bool flip = false) {
        if (index < 0 || index >= BOAT_COUNT) return false;
        selected = index;
        if (flip && boat().seats && !boat().sculling) reversed ^= 1 << (boat().seats / 2);
        auto& m = current();
        if (boat().fits(m))
            for (int i = 0; i < boat().seats; ++i) m.sculling[i] = boat().sculling;
        return true;
    }
    constexpr bool valid() const {
        if (selected >= BOAT_COUNT) return false;
        for (const auto& layout : layouts)
            if (!layout.valid()) return false;
        return true;
    }
    constexpr void importLegacy(const Assignments& map) {
        // Infer only a compatible layout. Do not relabel a single as a port
        // sensor, or discard sensors outside the supported boat types.
        selected = 0;
        bool any = false;
        for (const auto& slot : map.slots) any |= slot.id != 0;
        if (any)
            for (int i = 1; i < BOAT_COUNT; ++i)
                if (BOATS[i].fits(map) && (!selected || BOATS[i].seats < boat().seats)) selected = i;
        current() = map;
        select(selected, false);
    }
};

// Keep the original, manually labelled positions separate from placements
// made by redistribution. A reused 3P does not become 1P on a smaller boat.
struct Fleet : FleetV1 {
    uint8_t borrowed[LAYOUT_COUNT]{};

    constexpr bool copy(int layout, int slot) const { return borrowed[layout] & (1u << slot); }
    constexpr void replaceCurrent(const Assignments& next) {
        for (int k = 0; k < MAX_SENSORS; ++k)
            if (current().slots[k].id != next.slots[k].id) borrowed[boat().layout()] &= ~(1u << k);
        current() = next;
    }

    // Older builds recorded the same ID in several layouts without saying
    // which was first. Prefer the labelled quad, then other sculls, then sweep.
    constexpr void importV1(const FleetV1& saved) {
        static_cast<FleetV1&>(*this) = saved;
        constexpr int order[] = {4, 5, 3, 2, 1, 8, 7, 6, 0};
        for (int i = 0; i < LAYOUT_COUNT; ++i) {
            int layout = order[i];
            borrowed[layout] = 0;
            for (int k = 0; k < MAX_SENSORS; ++k) {
                uint16_t id = layouts[layout].slots[k].id;
                if (!id) continue;
                for (int j = 0; j < i; ++j)
                    if (layouts[order[j]].find(id) >= 0) borrowed[layout] |= 1u << k;
            }
        }
    }
};

// A stick may belong to several layouts. Keep reception times by ID, not
// slot: switching boats resets the stroke trackers, not the nearby sticks.
// Never store radio observations in the fleet1 preferences blob.
struct SensorPool {
    struct Stick {
        uint16_t id;
        uint8_t seat;
        uint8_t home;
        Side blade;
        uint32_t heard;
    };
    Stick sticks[LAYOUT_COUNT * MAX_SENSORS]{};
    int count = 0;

    constexpr int find(uint16_t id) const {
        for (int i = 0; i < count; ++i)
            if (sticks[i].id == id) return i;
        return -1;
    }
    constexpr void observe(uint16_t id, uint32_t now) {
        int i = find(id);
        if (i >= 0) sticks[i].heard = now;
    }
    constexpr void describe(uint16_t id, SensorView& sensor, uint32_t now) const {
        int i = find(id);
        if (i < 0) return;
        const auto& s = sticks[i];
        sensor.lid[0] = char('1' + s.seat);
        sensor.lid[1] = s.blade == Side::Port ? 'P' : s.blade == Side::Starboard ? 'S' : '\0';
        sensor.lid[2] = '\0';
        sensor.online = s.heard && now - s.heard < ONLINE_MS;
    }
    constexpr void refresh(const Fleet& f) {
        // Originals first, even if the selected boat contains a copy. If
        // the original was removed, keep the remaining copy accessible.
        SensorPool next;
        auto include = [&](const Boat& b, bool copies) {
            const auto& m = f.layouts[b.layout()];
            for (int seat = 0; seat < MAX_SEATS; ++seat) {
                for (Side side : {Side::Port, Side::Starboard, Side::Single}) {
                    int k = m.index(seat, side);
                    if (k < 0 || f.copy(b.layout(), k) != copies) continue;
                    auto id = m.slots[k].id;
                    if (next.find(id) >= 0) continue;
                    int old = find(id);
                    Side blade = side == Side::Single && b.seats && !b.sculling
                                   ? b.blade(seat, f.mirrored(b)) : side;
                    next.sticks[next.count++] = {id, uint8_t(seat), uint8_t(b.layout()), blade,
                                                 old < 0 ? 0 : sticks[old].heard};
                }
            }
        };
        for (bool copies : {false, true}) {
            include(f.boat(), copies);
            bool included[LAYOUT_COUNT]{};
            included[f.boat().layout()] = true;
            for (const auto& b : BOATS) {
                if (!included[b.layout()]) include(b, copies);
                included[b.layout()] = true;
            }
        }
        *this = next;
    }

    constexpr int arrange(Fleet& f, uint32_t now, Distribution mode) const {
        const auto& b = f.boat();
        if (!b.seats || !b.fits(f.current())) return 0;
        int layout = b.layout();
        for (int k = 0; k < MAX_SENSORS; ++k) {
            auto& slot = f.current().slots[k];
            if (!slot.id || !f.copy(layout, k)) continue;
            int i = find(slot.id);
            if (i >= 0 && sticks[i].home != layout) slot = {};
            f.borrowed[layout] &= ~(1u << k);
        }
        return fill(f, now, mode);
    }

    // Only fill vacancies, never replace a saved sensor. For each group
    // prefer the original seat and blade, then the blade, then any vacancy.
    constexpr int fill(Fleet& f, uint32_t now, Distribution mode = Distribution::ActiveFirst) const {
        const auto& b = f.boat();
        auto& m = f.current();
        if (!b.seats || !b.fits(m)) return 0;
        int added = 0;
        for (bool live : {true, false}) {
            for (int pass = 0; pass < 3; ++pass) {
                for (int i = 0; i < count; ++i) {
                    if (m.find(0) < 0) return added;
                    const auto& s = sticks[i];
                    bool awake = mode == Distribution::ActiveFirst && s.heard && now - s.heard < ONLINE_MS;
                    if (live != awake || m.find(s.id) >= 0) continue;
                    for (int n = 0; n < b.positions(); ++n) {
                        int seat = b.seatAt(n);
                        Side blade = b.bladeAt(n, f.mirrored());
                        if (pass == 0 && seat != s.seat) continue;
                        if (pass < 2 && blade != s.blade) continue;
                        int slot = m.assign(seat, b.sculling ? blade : Side::Single, s.id);
                        if (slot >= 0) {
                            f.borrowed[b.layout()] |= 1u << slot;
                            ++added;
                            break;
                        }
                    }
                }
            }
        }
        return added;
    }
};

// Freeze the proposed positions until the user chooses another mode.
// Only the live status, never the sensor order, changes while reviewing.
struct BoatPlan {
    Fleet fleet{};
    Distribution mode = Distribution::SeatOrder;
    int reused = 0;

    constexpr bool prepare(const Fleet& saved, const SensorPool& pool, int index, Distribution choice, uint32_t now) {
        fleet = saved;
        if (!fleet.select(index) || !fleet.boat().seats || !fleet.boat().fits(fleet.current())) return false;
        mode = choice;
        reused = pool.arrange(fleet, now, mode);
        return true;
    }
};
}  // namespace oars
