#pragma once

#include <stdint.h>
#include <string_view>

namespace startup {

enum class Page { Splash, Intro, Wifi, Email, Code, Name, Welcome, Oars, Updates, Sessions, ConfirmCleanup, Strava, Done };

enum class ModeChoice { None, Standard, Advanced };
constexpr int MODE_W = 540, MODE_H = 134, MODE_Y = 204, MODE_LEFT = 640 - MODE_W - 16, MODE_RIGHT = 640 + 16;

constexpr ModeChoice modeAt(int x, int y) {
    if (y < MODE_Y || y >= MODE_Y + MODE_H) return ModeChoice::None;
    if (x >= MODE_LEFT && x < MODE_LEFT + MODE_W) return ModeChoice::Standard;
    if (x >= MODE_RIGHT && x < MODE_RIGHT + MODE_W) return ModeChoice::Advanced;
    return ModeChoice::None;
}

constexpr int UPDATE_BUTTON_Y = 470, UPDATE_BUTTON_W = 392, UPDATE_BUTTON_H = 76;
constexpr int updateX(int i) { return 28 + i * 416; }
constexpr int updateButtonAt(int x, int y) {
    if (y < UPDATE_BUTTON_Y || y >= UPDATE_BUTTON_Y + UPDATE_BUTTON_H) return -1;
    for (int i = 0; i < 3; ++i)
        if (x >= updateX(i) && x < updateX(i) + UPDATE_BUTTON_W) return i;
    return -1;
}

enum class Review { None, Tablet, Sensors };

// All transitions are driven by taps or completed operations, never by a
// particular status string or by a delay in the main loop.
struct Flow {
    Review review = Review::None;
    bool homeRequested = false;
    Page page = Page::Splash;
    Page resume = Page::Email;
    bool waiting = false;
    bool returning = false;
    bool interacted = false;
    uint32_t since = 0;

    constexpr void begin(uint32_t now, bool signedIn, bool named) {
        returning = signedIn && named;
        page = !signedIn ? Page::Intro : named ? Page::Welcome : Page::Name;
        since = now;
    }

    constexpr void wifi(Page next = Page::Email) {
        resume = next;
        page = Page::Wifi;
    }

    constexpr void connected() { page = resume; }

    constexpr bool offerOars(bool advanced) const { return page == Page::Welcome && advanced; }

    // Only the initial path from mode selection can trigger a saved-network join. Returning
    // from the Wi-Fi picker or Cancel must not start another automatic retry.
    constexpr bool autoCheck(bool savedNetwork, bool interrupted) const {
        return (page == Page::Welcome || page == Page::Oars || page == Page::Updates) && savedNetwork && !interrupted;
    }

    constexpr void updates(uint32_t now) {
        review = Review::None;
        page = Page::Updates;
        since = now;
        interacted = false;
    }

    constexpr void requestReview(Review target) {
        interacted = true;
        review = target;
    }

    constexpr bool advanceUpdates(uint32_t now, bool pressed) const {
        return page == Page::Updates && !pressed && !interacted && !secondsLeft(now);
    }

    constexpr void leaveUpdates() {
        review = Review::None;
        interacted = true;
    }

    constexpr void home() {
        homeRequested = true;
        page = Page::Done;
    }

    constexpr void completed(bool success, bool signedIn, bool named) {
        waiting = false;
        if (!success) return;
        if (signedIn) page = named ? Page::Welcome : Page::Name;
        else page = Page::Code;  // code sent or resent
    }

    // The first choice waits for a tap. On subsequent boots give the owner
    // time to read both options even if the heart rate sensor connects early.
    constexpr bool autoStart(bool modeChosen, bool pairing) const {
        return page == Page::Welcome && returning && modeChosen && !interacted && !pairing;
    }

    constexpr uint32_t secondsLeft(uint32_t now) const {
        const uint32_t timeout = page == Page::Updates ? 5000 : 10000;
        uint32_t elapsed = now - since;
        return elapsed >= timeout ? 0 : (timeout - elapsed + 999) / 1000;
    }
};

constexpr bool validEmail(std::string_view address) {
    auto at = address.find('@');
    if (!at || at > 64 || address.rfind('@') != at) return false;
    auto dot = address.rfind('.');
    return dot != address.npos && dot > at + 1 && address.size() - dot >= 3 &&
           address.find_first_of(" ,;<>\"'") == address.npos;
}

}  // namespace startup
