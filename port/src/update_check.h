// Update check, from the Castle of Illusion port: asks GitHub for the newest release once, in the
// background, as the app starts.
#pragma once

#include <string>

// The releases page.
extern const char* const kReleasesUrl;

// Starts the check, on a thread of its own. Only the first call does anything.
void update_check_start();

// The newest release's tag (e.g. "v0.2.0-beta") once the check has found one newer than this
// build (BHB_VERSION); empty until then, and for good if there is none or the check fails.
std::string update_available();
