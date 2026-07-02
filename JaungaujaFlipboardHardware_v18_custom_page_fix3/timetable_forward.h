#pragma once

// Forward declaration for Arduino's automatic function-prototype generator.
// Without this, the generated prototype for parseTimetableLine(..., TimetableEntry &)
// can appear before the TimetableEntry struct definition and the sketch fails to compile.
struct TimetableEntry;
