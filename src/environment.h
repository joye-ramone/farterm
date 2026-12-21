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

// farterm's own environment, which is what a tab gets unless its profile changes it.
Environment own_environment();

// Text with %NAME% replaced by that variable of `env`, where there is one: as
// ExpandEnvironmentStrings does it, but with another environment than farterm's.
std::wstring expand_in(const Environment& env, const std::wstring& text);

// Makes the changes in `env`, in order: a value (with %NAME% in it as the
// variable is by then) replaces the variable or adds it, an empty one takes it away.
void change_environment(Environment& env, const Environment& changes);

// The block CreateProcess takes: sorted by name, upper and lower case the same,
// each "NAME=value" ending in a zero and one more zero at the end.
std::wstring environment_block(Environment env);