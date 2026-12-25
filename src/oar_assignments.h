#pragma once

#include "oars.h"

namespace oars {

// Persist the entire mapping in one versioned preferences entry. Slot indexes
// stay fixed when a single is relabelled, so its clock and zero stay intact.
struct Assignments {
    struct Slot {
        uint16_t id = 0;
        uint8_t seat = 0;
        uint8_t starboard = 0;
    };
    Slot slots[MAX_SENSORS]{};
    uint8_t sculling[MAX_SEATS]{};

    constexpr Side side(int k) const {
        if (!sculling[slots[k].seat]) return Side::Single;
        return slots[k].starboard ? Side::Starboard : Side::Port;
    }
    constexpr int find(uint16_t id) const {
        for (int k = 0; k < MAX_SENSORS; ++k)
            if (slots[k].id == id) return k;
        return -1;
    }
    constexpr int index(int seat, Side which) const {
        for (int k = 0; k < MAX_SENSORS; ++k)
            if (slots[k].id && slots[k].seat == seat && side(k) == which) return k;
        return -1;
    }
    constexpr bool both(int seat) const {
        return index(seat, Side::Port) >= 0 && index(seat, Side::Starboard) >= 0;
    }
    constexpr bool canAssign(int seat, Side which) const {
        return seat >= 0 && seat < MAX_SEATS && sculling[seat] == (which != Side::Single) &&
               index(seat, which) < 0 && find(0) >= 0;
    }
    constexpr int assign(int seat, Side which, uint16_t id) {
        if (!id || find(id) >= 0 || !canAssign(seat, which)) return -1;
        int k = find(0);
        slots[k] = {id, (uint8_t)seat, (uint8_t)(which == Side::Starboard)};
        return k;
    }
    constexpr bool setMode(int seat, Side existing) {
        if (seat < 0 || seat >= MAX_SEATS || both(seat)) return false;
        if (sculling[seat] == (existing != Side::Single)) return true;
        for (Slot& slot : slots)
            if (slot.id && slot.seat == seat) slot.starboard = existing == Side::Starboard;
        sculling[seat] = existing != Side::Single;
        return true;
    }
    // Guided setup saves the side and sensor together. Adding a second oar
    // to a single puts the existing sensor on the opposite side, in place.
    constexpr bool addOar(int seat, Side which, uint16_t id) {
        if (!id || find(id) >= 0 || find(0) < 0 || seat < 0 || seat >= MAX_SEATS) return false;
        if (which == Side::Single && (index(seat, Side::Port) >= 0 || index(seat, Side::Starboard) >= 0))
            return false;
        Side existing = which == Side::Single ? Side::Single :
                        which == Side::Port ? Side::Starboard : Side::Port;
        return setMode(seat, existing) && assign(seat, which, id) >= 0;
    }
    constexpr bool valid() const {
        for (auto mode : sculling)
            if (mode > 1) return false;
        for (int k = 0; k < MAX_SENSORS; ++k) {
            const Slot& s = slots[k];
            if (s.seat >= MAX_SEATS || s.starboard > sculling[s.seat]) return false;
            if (s.id && (find(s.id) != k || index(s.seat, side(k)) != k)) return false;
        }
        return true;
    }
};

}  // namespace oars
