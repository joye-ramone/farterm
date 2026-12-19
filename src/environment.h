// The environment programs in new tabs get, kept up to date while farterm runs.
//
// A process has the environment it was started with, and so have the programs it
// starts. What an installer adds to PATH later is known to Windows, which gives
// it to programs started from the desktop, but not to farterm and its tabs.

#pragma once

#include <string>
#include <utility>
#include <vector>

using Environment = std::vector<std::pair<std::wstring, std::wstring>>; // name, value

// What Windows gives a program started from the desktop now. Empty if it does not say.
Environment system_environment();

// Takes what has changed from `before` to `now` over into farterm's own
// environment, which new tabs get. A variable that farterm was started with
// another value of is left alone; of PATH, the folders that came and went are
// added and taken out, and the others stay.
void follow_environment(const Environment& before, const Environment& now);