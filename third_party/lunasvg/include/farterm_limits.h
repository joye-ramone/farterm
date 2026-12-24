#pragma once

// Added for farterm (see VERSION.txt). An SVG file can be written so that a few
// hundred bytes of it stand for billions of elements, or for hours of drawing.
// These are the limits for the document that is worked on by this thread.

#include <cstddef>

namespace lunasvg {

struct WorkLimits {
    size_t        elements = 0;      // in the tree, copies made for <use> included
    size_t        nesting = 0;       // of elements, and of patterns, masks and markers while drawing
    unsigned long milliseconds = 0;  // for all of it
};

// Starts counting anew.
void beginWork(const WorkLimits& limits);

// Whether a limit was met since beginWork: the document is not complete then.
bool workWasCut();

} // namespace lunasvg
