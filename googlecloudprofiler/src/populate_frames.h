#ifndef THIRD_PARTY_PY_GOOGLECLOUDPROFILER_SRC_POPULATE_FRAMES_H_
#define THIRD_PARTY_PY_GOOGLECLOUDPROFILER_SRC_POPULATE_FRAMES_H_

#include <Python.h>

#include "stacktraces.h"

constexpr int kPopulateFramesFailed = -1;

/**
 * Populates the CallFrame array with at-most kMaxFramesToCapture python frames
 * from the provided PyThreadState. Returns the number of frames populated
 * (>= 0), or kPopulateFramesFailed on an unreadable or invalid frame walk.
 */
int PopulateFrames(CallFrame *frames, PyThreadState *ts);

/**
 * Validates (with the GIL held) that `code` points to a readable PyCodeObject.
 */
bool IsReadableCodeObject(PyCodeObject *code);

/**
 * Validates (with the GIL held) that `byte_offset` is within `code`'s bytecode
 * bounds (or the 3.11-3.12 pre-start sentinel) before calling PyCode_Addr2Line.
 */
bool IsValidCodeByteOffset(const PyCodeObject *code, int byte_offset);

#endif  // THIRD_PARTY_PY_GOOGLECLOUDPROFILER_SRC_POPULATE_FRAMES_H_
