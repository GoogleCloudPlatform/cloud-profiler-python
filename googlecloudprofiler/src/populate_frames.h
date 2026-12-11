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

#endif  // THIRD_PARTY_PY_GOOGLECLOUDPROFILER_SRC_POPULATE_FRAMES_H_
