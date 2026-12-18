#include "populate_frames.h"

#include <Python.h>
#include <errno.h>
#include <sys/uio.h>
#include <unistd.h>

#include <climits>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <system_error>
#include <type_traits>

#include "stacktraces.h"

// 0x030B0000 is 3.11.
#define PY_311 0x030B0000
#define PY_312 0x030C0000
#define PY_313 0x030D0000
#define PY_314 0x030E0000

#if PY_VERSION_HEX < PY_311
#error "The CPU profiler requires Python 3.11 or later."
#endif
#if PY_VERSION_HEX >= PY_314
#error "The CPU profiler does not support Python 3.14 or later yet."
#endif
#ifdef Py_GIL_DISABLED
#error "The CPU profiler does not support free-threaded builds of Python."
#endif

/**
 * The PyFrameObject structure members have been removed from the public C API
 * in 3.11:
https://docs.python.org/3/whatsnew/3.11.html#pyframeobject-3-11-hiding.
 *
 * Instead, getters are provided which participate in reference counting; since
 * this code runs as part of the SIGPROF handler, it cannot modify Python
 * objects (including their refcounts) and the getters can't be used. Instead,
 * we expose the internal _PyInterpreterFrame and use that directly, reading
 * interpreter memory through process_vm_readv so torn/unmapped pointers return
 * EFAULT instead of faulting the process.
 *
 */

#define Py_BUILD_CORE
#include "internal/pycore_frame.h"
#undef Py_BUILD_CORE

namespace {

// Absolute cap on frames visited per SIGPROF sample so a cycle of skipped
// frames cannot spin inside the handler.
constexpr int kMaxWalkSteps = 4 * kMaxFramesToCapture;
constexpr int kCodeUnitBytes = sizeof(_Py_CODEUNIT);
constexpr int kInvalidByteOffset = INT_MIN;

// Opt-in byte count for SafeRead<T>. Deliberately left undefined so any new
// type read from interpreter memory requires an explicit specialization
// choosing sizeof(T) vs offsetof(T, trailing_flex_array).
template <typename T>
struct SafeReadTraits;

// Read only the fixed header prefix of _PyInterpreterFrame and PyCodeObject
// (excluding trailing flexible arrays localsplus / co_code_adaptive) to avoid
// reading past a page or chunk boundary on zero-local frames or empty code.
template <>
struct SafeReadTraits<_PyInterpreterFrame> {
  static constexpr size_t kSize = offsetof(_PyInterpreterFrame, localsplus);
};

template <>
struct SafeReadTraits<PyCodeObject> {
  static constexpr size_t kSize = offsetof(PyCodeObject, co_code_adaptive);
};

template <>
struct SafeReadTraits<uint64_t> {
  static constexpr size_t kSize = sizeof(uint64_t);
};

// Copies SafeReadTraits<T>::kSize bytes from src via process_vm_readv for
// `pid`. Returns std::nullopt on nullptr, EFAULT, or short read instead of
// faulting the process.
template <typename T>
std::optional<T> SafeRead(pid_t pid, const T *src) {
  static_assert(std::is_trivially_copyable<T>::value,
                "SafeRead requires a trivially copyable type");
  if (src == nullptr) {
    return std::nullopt;
  }
  constexpr size_t kSize = SafeReadTraits<T>::kSize;
  T dst{};
  struct iovec local = {&dst, kSize};
  struct iovec remote = {const_cast<T *>(src), kSize};
  if (process_vm_readv(pid, &local, 1, &remote, 1, 0) !=
      static_cast<ssize_t>(kSize)) {
    return std::nullopt;
  }
  return dst;
}

// C-stack shim frames were added in CPython 3.12.
#if PY_VERSION_HEX >= PY_312
bool IsShimFrame(const _PyInterpreterFrame &frame) {
  return frame.owner == FRAME_OWNED_BY_CSTACK;
}
#else
bool IsShimFrame(const _PyInterpreterFrame &frame) {
  (void)frame;
  return false;
}
#endif

// CPython 3.13 vs 3.11-3.12 interpreter-frame layout adapters.
#if PY_VERSION_HEX >= PY_313
constexpr bool kAllowPreStartInstruction = false;

std::optional<const _PyInterpreterFrame *> InitialFrame(
    pid_t pid, const PyThreadState *ts) {
  (void)pid;
  return ts->current_frame;
}

PyCodeObject *FrameCodeAddress(const _PyInterpreterFrame &frame) {
  return reinterpret_cast<PyCodeObject *>(frame.f_executable);
}

const _Py_CODEUNIT *FrameInstruction(const _PyInterpreterFrame &frame) {
  return frame.instr_ptr;
}
#else
// On 3.11-3.12, newly created frames initialize prev_instr to
// _PyCode_CODE(code) - 1 (a CPython eval-loop optimization that pre-increments
// before dispatching):
// https://github.com/python/cpython/blob/v3.12.12/Include/internal/pycore_frame.h#L130
constexpr bool kAllowPreStartInstruction = true;

template <>
struct SafeReadTraits<_PyInterpreterFrame *> {
  static constexpr size_t kSize = sizeof(_PyInterpreterFrame *);
};

std::optional<const _PyInterpreterFrame *> InitialFrame(
    pid_t pid, const PyThreadState *ts) {
  if (ts->cframe == nullptr) {
    return nullptr;
  }
  return SafeRead(pid, &ts->cframe->current_frame);
}

PyCodeObject *FrameCodeAddress(const _PyInterpreterFrame &frame) {
  return frame.f_code;
}

const _Py_CODEUNIT *FrameInstruction(const _PyInterpreterFrame &frame) {
  return frame.prev_instr;
}
#endif

int FrameByteOffset(const _PyInterpreterFrame &frame, PyCodeObject *code_addr,
                    const PyCodeObject &code_copy) {
  const Py_ssize_t code_units = Py_SIZE(&code_copy);
  if (code_units < 0 || code_units > INT_MAX / kCodeUnitBytes) {
    return kInvalidByteOffset;
  }
  const uintptr_t code_start = reinterpret_cast<uintptr_t>(code_addr) +
                               SafeReadTraits<PyCodeObject>::kSize;
  const uintptr_t instr_addr =
      reinterpret_cast<uintptr_t>(FrameInstruction(frame));
  const uintptr_t code_bytes =
      static_cast<uintptr_t>(code_units) * sizeof(_Py_CODEUNIT);
  if (instr_addr >= code_start && instr_addr - code_start < code_bytes) {
    return static_cast<int>(instr_addr - code_start);
  }
  if (kAllowPreStartInstruction && instr_addr < code_start &&
      code_start - instr_addr == sizeof(_Py_CODEUNIT)) {
    return -kCodeUnitBytes;
  }
  return kInvalidByteOffset;
}

}  // namespace

std::optional<std::string> CpuProfilingUnsupportedReason() {
  // Non-zero pattern to verify SafeRead actually copied all 8 bytes.
  const uint64_t expected = 0x0123456789abcdefULL;
  errno = 0;
  auto actual = SafeRead(getpid(), &expected);
  if (actual && *actual == expected) {
    return std::nullopt;
  }
  const int err = errno;
  std::string detail =
      (err != 0)
          ? "failed with errno=" + std::to_string(err) + " (" +
                std::system_category().message(err) + ")"
          : "returned unexpected data";
  return "CPU profiling requires the Linux process_vm_readv syscall, which " +
         detail +
         ". Older container runtimes (Docker < 23.0, containerd < 1.7) "
         "or custom seccomp profiles may block process_vm_readv.";
}

bool IsReadableCodeObject(PyCodeObject *code) {
  auto code_copy = SafeRead(getpid(), code);
  return code_copy && Py_IS_TYPE(&*code_copy, &PyCode_Type);
}

bool IsValidCodeByteOffset(const PyCodeObject *code, int byte_offset) {
  const Py_ssize_t code_units = Py_SIZE(code);
  if (code_units < 0 || code_units > INT_MAX / kCodeUnitBytes) {
    return false;
  }
  if (byte_offset >= 0 && byte_offset < code_units * kCodeUnitBytes) {
    return true;
  }
  return kAllowPreStartInstruction && byte_offset == -kCodeUnitBytes;
}

int PopulateFrames(CallFrame *frames, PyThreadState *ts) {
  if (ts == nullptr) {
    frames[0].lineno = kNoPyState;
    frames[0].py_code = nullptr;
    return 1;
  }

  const pid_t pid = getpid();
  auto initial_frame = InitialFrame(pid, ts);
  if (!initial_frame) {
    return kPopulateFramesFailed;
  }
  const _PyInterpreterFrame *frame_addr = *initial_frame;
  int num_frames = 0;
  int steps = 0;

  while (frame_addr != nullptr && num_frames < kMaxFramesToCapture) {
    if (++steps > kMaxWalkSteps) {
      return kPopulateFramesFailed;
    }

    auto frame = SafeRead(pid, frame_addr);
    if (!frame || frame->previous == frame_addr) {
      return kPopulateFramesFailed;
    }
    if (IsShimFrame(*frame)) {
      frame_addr = frame->previous;
      continue;
    }

    PyCodeObject *code_addr = FrameCodeAddress(*frame);
    auto code_copy = SafeRead(pid, code_addr);
    if (!code_copy || !Py_IS_TYPE(&*code_copy, &PyCode_Type)) {
      return kPopulateFramesFailed;
    }

    const int byte_offset = FrameByteOffset(*frame, code_addr, *code_copy);
    if (byte_offset == kInvalidByteOffset) {
      return kPopulateFramesFailed;
    }

    const bool is_incomplete =
        frame->owner != FRAME_OWNED_BY_GENERATOR &&
        (byte_offset / kCodeUnitBytes) < code_copy->_co_firsttraceable;
    if (!is_incomplete) {
      frames[num_frames].py_code = code_addr;
      frames[num_frames].lineno = byte_offset;
      num_frames++;
    }

    frame_addr = frame->previous;
  }

  return num_frames;
}
