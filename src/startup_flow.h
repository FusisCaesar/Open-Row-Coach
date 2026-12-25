#pragma once

#include <stdint.h>
#include <string_view>

namespace startup {

enum class Page { Splash, Intro, Wifi, Email, Code, Name, Welcome, Oars, Sessions, ConfirmCleanup, Strava, Done };

// All transitions are driven by taps or completed operations, never by a
// particular status string or by a delay in the main loop.
struct Flow {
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
        return (page == Page::Welcome || page == Page::Oars) && savedNetwork && !interrupted;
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
        constexpr uint32_t timeout = 10000;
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
