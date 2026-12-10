// Copyright 2018 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// This module defines unit test cases that can be called from Python.
// The convention is that every function defined in this module that
// starts with "test_" is a test case, which returns a string as error
// message if the test failed. An empty string indicates the test passed.

#include <Python.h>
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "clock.h"
#include "profiler.h"

// 0x030B0000 is 3.11.
#define PY_311 0x030B0000
#define PY_312 0x030C0000
#define PY_313 0x030D0000
#if PY_VERSION_HEX < PY_311
#error "Unit tests require Python 3.11 or later."
#endif

#define Py_BUILD_CORE
#include "internal/pycore_frame.h"
#undef Py_BUILD_CORE

using PyFrameImpl = _PyInterpreterFrame;

namespace {
PyThreadState *fake_thread_state = nullptr;
PyThreadState *FakeGetThreadState() { return fake_thread_state; }

struct TestFrame {
  std::string name;
  std::string filename;
  int lineno;
};

_Py_CODEUNIT *CodeStart(PyCodeObject *co) {
  return reinterpret_cast<_Py_CODEUNIT *>(co->co_code_adaptive);
}

// CPython 3.13 vs 3.11-3.12 frame/thread-state test adapters.
#if PY_VERSION_HEX >= PY_313
void SetFrameCode(_PyInterpreterFrame *f, PyCodeObject *co) {
  f->f_executable = reinterpret_cast<PyObject *>(co);
}

PyCodeObject *GetFrameCode(_PyInterpreterFrame *f) {
  return reinterpret_cast<PyCodeObject *>(f->f_executable);
}

void SetFrameInstr(_PyInterpreterFrame *f, _Py_CODEUNIT *instr) {
  f->instr_ptr = instr;
}

void InitThreadState(PyThreadState *ts) { *ts = {}; }

void setPyFrame(PyThreadState *ts, _PyInterpreterFrame *frame) {
  ts->current_frame = frame;
}
#else
void SetFrameCode(_PyInterpreterFrame *f, PyCodeObject *co) { f->f_code = co; }

PyCodeObject *GetFrameCode(_PyInterpreterFrame *f) { return f->f_code; }

void SetFrameInstr(_PyInterpreterFrame *f, _Py_CODEUNIT *instr) {
  f->prev_instr = instr;
}

void InitThreadState(PyThreadState *ts) {
  *ts = {};
  ts->cframe = &ts->root_cframe;
}

void setPyFrame(PyThreadState *ts, _PyInterpreterFrame *frame) {
  ts->cframe->current_frame = frame;
}
#endif

_PyInterpreterFrame *buildCallStack(std::vector<TestFrame> *frames) {
  _PyInterpreterFrame dummy = {};
  _PyInterpreterFrame *prev = &dummy;
  for (const auto &frame : *frames) {
    PyCodeObject *co = PyCode_NewEmpty(frame.filename.c_str(),
                                       frame.name.c_str(), frame.lineno);
    _PyInterpreterFrame *f = new _PyInterpreterFrame();
    SetFrameCode(f, co);
    // Make the frame complete. Copied from
    // https://github.com/python/cpython/blob/v3.11.4/Objects/frameobject.c#L1068-L1069
    SetFrameInstr(f, CodeStart(co) + co->_co_firsttraceable);

    prev->previous = f;
    prev = f;
  }

  _PyInterpreterFrame *head = dummy.previous;
  return head;
}

void clearCallStack(_PyInterpreterFrame *frame) {
  while (frame != nullptr) {
    _PyInterpreterFrame *back = frame->previous;
    PyCodeObject *co = GetFrameCode(frame);
    if (co != nullptr) {
      Py_DECREF(co);
    }
    delete frame;
    frame = back;
  }
}

int count(PyObject *traces, std::vector<TestFrame> trace) {
  PyObject *key, *value;
  Py_ssize_t pos = 0;
  uint64_t count = 0;
  while (PyDict_Next(traces, &pos, &key, &value)) {
    Py_ssize_t len = PyTuple_GET_SIZE(key);
    if (len != static_cast<Py_ssize_t>(trace.size())) {
      continue;
    }
    bool equal = true;
    for (int i = 0; i < len; i++) {
      PyObject *f = PyTuple_GetItem(key, i);
      std::string name = PyUnicode_AsUTF8(PyTuple_GetItem(f, 0));
      std::string filename = PyUnicode_AsUTF8(PyTuple_GetItem(f, 1));
      int lineno = PyLong_AsLong(PyTuple_GetItem(f, 2));
      if (trace[i].name != name || trace[i].filename != filename ||
          trace[i].lineno != lineno) {
        equal = false;
        break;
      }
    }
    if (equal) {
      count += PyLong_AsUnsignedLong(value);
    }
  }
  return count;
}

std::string expect_eq(int expected, int value, std::string name) {
  if (expected != value) {
    return name + ": " + "got: " + std::to_string(value) +
           ", want: " + std::to_string(expected) + ".\n";
  }
  return "";
}

struct ProfilerTestEnv {
  struct SigprofRestorer {
    struct sigaction old_action;
    bool valid;
    SigprofRestorer()
        : valid(sigaction(SIGPROF, nullptr, &old_action) == 0) {}
    ~SigprofRestorer() {
      if (valid) {
        sigaction(SIGPROF, &old_action, nullptr);
      }
    }
  };

  SigprofRestorer sigprof_restorer;
  GetThreadStateFunc old_get_thread_state;
  PyThreadState *old_fake_thread_state;
  CPUProfiler profiler;
  CodeDeallocHook dealloc_hook;
  PyThreadState thread_state;

  ProfilerTestEnv()
      : old_get_thread_state(get_thread_state_func),
        old_fake_thread_state(fake_thread_state),
        profiler(10 * kNanosPerSecond, 10 * kNanosPerMilli) {
    get_thread_state_func = FakeGetThreadState;
    InitThreadState(&thread_state);
    fake_thread_state = &thread_state;
  }

  ~ProfilerTestEnv() {
    fake_thread_state = old_fake_thread_state;
    get_thread_state_func = old_get_thread_state;
  }

  void Sample(_PyInterpreterFrame *frame) {
    setPyFrame(&thread_state, frame);
    profiler.Handle(SIGPROF, 0, 0);
  }

  PyObject *CollectTraces() {
    profiler.Flush();
    return profiler.PythonTraces();
  }
};

static PyObject *TestCollectTraces(PyObject *self, PyObject *args) {
  CPUProfiler p(10 * kNanosPerSecond, 10 * kNanosPerMilli);
  get_thread_state_func = FakeGetThreadState;
  CodeDeallocHook dealloc_hook;

  fake_thread_state = nullptr;
  p.Handle(SIGPROF, 0, 0);

  PyThreadState test_thread_state;
  InitThreadState(&test_thread_state);
  fake_thread_state = &test_thread_state;
  std::vector<TestFrame> f1{{"func1", "file1", 1}};
  PyFrameImpl *frame1 = buildCallStack(&f1);
  setPyFrame(fake_thread_state, frame1);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);

  std::vector<TestFrame> f2{{"func1", "file1", 1}, {"func2", "file4", 8}};
  PyFrameImpl *frame2 = buildCallStack(&f2);
  setPyFrame(fake_thread_state, frame2);

  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);

  p.Flush();
  PyObject *traces = p.PythonTraces();

  std::string error_msg;
  error_msg +=
      expect_eq(1,
                count(traces,
                      std::vector<TestFrame>{
                          {"[Unknown - No Python thread state]", "", -1}}),
                "NoPyThreadStateTrace");
  error_msg += expect_eq(2, count(traces, f1), "Trace1");
  error_msg += expect_eq(4, count(traces, f2), "Trace2");

  Py_DECREF(traces);
  clearCallStack(frame1);
  clearCallStack(frame2);

  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestCollectLongTraces(PyObject *self, PyObject *args) {
  CPUProfiler p(10 * kNanosPerSecond, 10 * kNanosPerMilli);
  get_thread_state_func = FakeGetThreadState;
  CodeDeallocHook dealloc_hook;

  PyThreadState test_thread_state;
  InitThreadState(&test_thread_state);
  fake_thread_state = &test_thread_state;

  std::vector<TestFrame> f1;
  for (int i = 0; i < kMaxFramesToCapture; i++) {
    f1.push_back({"func" + std::to_string(i), "file" + std::to_string(i), i});
  }
  PyFrameImpl *frame1 = buildCallStack(&f1);
  setPyFrame(fake_thread_state, frame1);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);

  std::vector<TestFrame> f2 = f1;
  for (int i = 0; i < 100; i++) {
    f2.push_back({"func" + std::to_string(i), "file" + std::to_string(i), i});
  }
  PyFrameImpl *frame2 = buildCallStack(&f2);
  setPyFrame(fake_thread_state, frame2);

  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);

  p.Flush();
  PyObject *traces = p.PythonTraces();

  std::string error_msg = expect_eq(6, count(traces, f1), "MaxFrameTrace");

  Py_DECREF(traces);
  clearCallStack(frame1);
  clearCallStack(frame2);

  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestWithDeallocatedCodeObject(PyObject *self, PyObject *args) {
  CPUProfiler p(10 * kNanosPerSecond, 10 * kNanosPerMilli);
  get_thread_state_func = FakeGetThreadState;
  CodeDeallocHook dealloc_hook;

  PyThreadState test_thread_state;
  InitThreadState(&test_thread_state);
  fake_thread_state = &test_thread_state;

  std::vector<TestFrame> f;
  std::vector<TestFrame> expected;
  for (int i = 0; i < 100; i++) {
    f.push_back({"func" + std::to_string(i), "file" + std::to_string(i), i});
    // Line numbers are resolved at report time under the GIL; code objects
    // deallocated during collection report line 0.
    expected.push_back(
        {"func" + std::to_string(i), "file" + std::to_string(i), 0});
  }
  PyFrameImpl *frame = buildCallStack(&f);
  setPyFrame(fake_thread_state, frame);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);

  clearCallStack(frame);

  p.Flush();
  PyObject *traces = p.PythonTraces();

  std::string error_msg = expect_eq(2, count(traces, expected), "Trace");

  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestUnmappedFramePointer(PyObject *self, PyObject *args) {
  ProfilerTestEnv env;

  size_t page_size = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  void *unreadable = mmap(nullptr, page_size, PROT_NONE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (unreadable == MAP_FAILED) {
    return PyUnicode_FromString("mmap(PROT_NONE) failed");
  }

  // 1. Frame 0 itself is unreadable.
  env.Sample(static_cast<_PyInterpreterFrame *>(unreadable));

  // 2. Valid frame 0 with unreadable `previous` -> whole sample rejected.
  std::vector<TestFrame> top_frame{{"valid_top", "valid.py", 10}};
  _PyInterpreterFrame *mid_bad_prev = buildCallStack(&top_frame);
  mid_bad_prev->previous = static_cast<_PyInterpreterFrame *>(unreadable);
  env.Sample(mid_bad_prev);
  mid_bad_prev->previous = nullptr;
  clearCallStack(mid_bad_prev);

  // 3. Unreadable code pointer with valid `previous` -> whole sample rejected.
  std::vector<TestFrame> caller_frame{{"valid_caller", "valid.py", 20}};
  _PyInterpreterFrame *valid_caller = buildCallStack(&caller_frame);
  _PyInterpreterFrame *bad_code_frame = new _PyInterpreterFrame();
  SetFrameCode(bad_code_frame, static_cast<PyCodeObject *>(unreadable));
  bad_code_frame->previous = valid_caller;
  env.Sample(bad_code_frame);
  delete bad_code_frame;
  clearCallStack(valid_caller);

  munmap(unreadable, page_size);

  PyObject *traces = env.CollectTraces();
  std::string error_msg;
  error_msg += expect_eq(
      3, count(traces, std::vector<TestFrame>{{"[Unknown]", "", 0}}),
      "UnmappedFrameUnknown");
  error_msg += expect_eq(0, count(traces, top_frame), "NoTruncatedTopFrame");
  error_msg +=
      expect_eq(0, count(traces, caller_frame), "NoTruncatedCallerFrame");
  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestNonCodeObject(PyObject *self, PyObject *args) {
  ProfilerTestEnv env;

  _PyInterpreterFrame *f = new _PyInterpreterFrame();
  SetFrameCode(f, reinterpret_cast<PyCodeObject *>(Py_None));
  env.Sample(f);
  delete f;

  PyObject *traces = env.CollectTraces();
  std::string error_msg = expect_eq(
      1, count(traces, std::vector<TestFrame>{{"[Unknown]", "", 0}}),
      "NonCodeUnknown");
  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestOobInstructionPointer(PyObject *self, PyObject *args) {
  ProfilerTestEnv env;

  PyCodeObject *co = PyCode_NewEmpty("oob.py", "oob_fn", 10);
  _PyInterpreterFrame *f = new _PyInterpreterFrame();
  SetFrameCode(f, co);
  // Past end of bytecode array.
  SetFrameInstr(f, CodeStart(co) + Py_SIZE(co) + 10);
  env.Sample(f);

  // Far below start of bytecode array.
  SetFrameInstr(f, CodeStart(co) - 5);
  env.Sample(f);

  delete f;
  Py_DECREF(co);

  PyObject *traces = env.CollectTraces();
  std::string error_msg = expect_eq(
      2, count(traces, std::vector<TestFrame>{{"[Unknown]", "", 0}}),
      "OobInstrUnknown");
  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestCycleDetection(PyObject *self, PyObject *args) {
  ProfilerTestEnv env;

  // 1. 1-frame self-loop.
  std::vector<TestFrame> f1{{"self_loop", "cycle.py", 1}};
  _PyInterpreterFrame *self_frame = buildCallStack(&f1);
  self_frame->previous = self_frame;
  env.Sample(self_frame);
  self_frame->previous = nullptr;
  clearCallStack(self_frame);

  // 2. 2-frame cycle of skipped incomplete frames, exercising kMaxWalkSteps.
  PyCodeObject *skip_co = PyCode_NewEmpty("skip.py", "skip_fn", 1);
  skip_co->_co_firsttraceable = 1;
  _PyInterpreterFrame *skip_a = new _PyInterpreterFrame();
  _PyInterpreterFrame *skip_b = new _PyInterpreterFrame();
  SetFrameCode(skip_a, skip_co);
  SetFrameCode(skip_b, skip_co);
  SetFrameInstr(skip_a, CodeStart(skip_co));
  SetFrameInstr(skip_b, CodeStart(skip_co));
  skip_a->owner = FRAME_OWNED_BY_THREAD;
  skip_b->owner = FRAME_OWNED_BY_THREAD;
  skip_a->previous = skip_b;
  skip_b->previous = skip_a;
  env.Sample(skip_a);
  delete skip_a;
  delete skip_b;
  Py_DECREF(skip_co);

  PyObject *traces = env.CollectTraces();
  std::string error_msg = expect_eq(
      2, count(traces, std::vector<TestFrame>{{"[Unknown]", "", 0}}),
      "CycleUnknown");
  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestInterpreterOwnedFrames(PyObject *self, PyObject *args) {
#if PY_VERSION_HEX < PY_312
  return PyUnicode_FromString("");
#else
  ProfilerTestEnv env;

  std::vector<TestFrame> real_frames{{"real_fn", "real.py", 42}};
  _PyInterpreterFrame *real = buildCallStack(&real_frames);

  _PyInterpreterFrame *shim = new _PyInterpreterFrame();
  shim->owner = FRAME_OWNED_BY_CSTACK;
  shim->previous = real;
  env.Sample(shim);

  PyObject *traces = env.CollectTraces();
  std::string error_msg =
      expect_eq(1, count(traces, real_frames), "SkipInterpreterShim");
  Py_DECREF(traces);
  delete shim;
  clearCallStack(real);
  return PyUnicode_FromString(error_msg.c_str());
#endif
}

static PyObject *TestInvalidCFrame(PyObject *self, PyObject *args) {
#if PY_VERSION_HEX >= PY_313
  return PyUnicode_FromString("");
#else
  ProfilerTestEnv env;

  // 1. Null cframe -> empty walk (not an error).
  env.thread_state.cframe = nullptr;
  env.profiler.Handle(SIGPROF, 0, 0);

  // 2. Unreadable cframe -> whole sample rejected as [Unknown].
  size_t page_size = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  void *unreadable = mmap(nullptr, page_size, PROT_NONE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (unreadable == MAP_FAILED) {
    return PyUnicode_FromString("mmap(PROT_NONE) failed");
  }
  env.thread_state.cframe =
      static_cast<decltype(env.thread_state.cframe)>(unreadable);
  env.profiler.Handle(SIGPROF, 0, 0);
  munmap(unreadable, page_size);

  PyObject *traces = env.CollectTraces();
  std::string error_msg;
  error_msg += expect_eq(
      1, count(traces, std::vector<TestFrame>{{"[Unknown]", "", 0}}),
      "UnmappedCFrameUnknown");
  error_msg += expect_eq(1, static_cast<int>(PyDict_Size(traces)),
                         "NullCFrameNotRecorded");
  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
#endif
}

static PyObject *TestPreStartInstruction(PyObject *self, PyObject *args) {
  ProfilerTestEnv env;

  std::vector<TestFrame> caller_frames{{"caller_fn", "caller.py", 10}};
  _PyInterpreterFrame *caller = buildCallStack(&caller_frames);

  PyCodeObject *co = PyCode_NewEmpty("prestart.py", "prestart_fn", 20);
  _PyInterpreterFrame *top = new _PyInterpreterFrame();
  SetFrameCode(top, co);
  SetFrameInstr(top, CodeStart(co) - 1);
  top->previous = caller;

  // Normal frame at code_start - 1 is skipped on 3.11-3.12, rejected on 3.13.
  top->owner = FRAME_OWNED_BY_THREAD;
  env.Sample(top);

  // Generator frame at code_start - 1 reaches PyCode_Addr2Line(co, -2) on
  // 3.11-3.12, and is rejected on 3.13.
  top->owner = FRAME_OWNED_BY_GENERATOR;
  env.Sample(top);

  PyObject *traces = env.CollectTraces();
  std::string error_msg;
#if PY_VERSION_HEX >= PY_313
  error_msg = expect_eq(
      2, count(traces, std::vector<TestFrame>{{"[Unknown]", "", 0}}),
      "PreStartRejectedOn313");
#else
  std::vector<TestFrame> gen_and_caller{{"prestart_fn", "prestart.py", 20},
                                        {"caller_fn", "caller.py", 10}};
  error_msg +=
      expect_eq(1, count(traces, caller_frames), "PreStartSkippedOn311_312");
  error_msg += expect_eq(1, count(traces, gen_and_caller),
                         "PreStartGeneratorResolvedOn311_312");
#endif
  Py_DECREF(traces);
  delete top;
  Py_DECREF(co);
  clearCallStack(caller);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestIncompleteFrame(PyObject *self, PyObject *args) {
  ProfilerTestEnv env;

  std::vector<TestFrame> caller_frames{{"caller_fn", "caller.py", 10}};
  _PyInterpreterFrame *caller = buildCallStack(&caller_frames);

  PyCodeObject *co = PyCode_NewEmpty("callee.py", "callee_fn", 20);
  co->_co_firsttraceable = 1;

  _PyInterpreterFrame *top = new _PyInterpreterFrame();
  SetFrameCode(top, co);
  SetFrameInstr(top, CodeStart(co));
  top->previous = caller;

  // Normal frame below _co_firsttraceable is skipped; caller is still captured.
  top->owner = FRAME_OWNED_BY_THREAD;
  env.Sample(top);

  // Generator frame below _co_firsttraceable is kept.
  top->owner = FRAME_OWNED_BY_GENERATOR;
  env.Sample(top);

  PyObject *traces = env.CollectTraces();
  std::vector<TestFrame> gen_and_caller{{"callee_fn", "callee.py", 20},
                                        {"caller_fn", "caller.py", 10}};
  std::string error_msg;
  error_msg +=
      expect_eq(1, count(traces, caller_frames), "NormalIncompleteSkipped");
  error_msg +=
      expect_eq(1, count(traces, gen_and_caller), "GeneratorFrameKept");
  Py_DECREF(traces);
  delete top;
  Py_DECREF(co);
  clearCallStack(caller);
  return PyUnicode_FromString(error_msg.c_str());
}

static PyObject *TestUnreadableCodeAtReportTime(PyObject *self,
                                                PyObject *args) {
  ProfilerTestEnv env;

  size_t page_size = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  void *page = mmap(nullptr, page_size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (page == MAP_FAILED) {
    return PyUnicode_FromString("mmap failed");
  }

  PyCodeObject *real_co = PyCode_NewEmpty("gone.py", "gone_fn", 10);
  const size_t copy_bytes =
      offsetof(PyCodeObject, co_code_adaptive) +
      static_cast<size_t>(Py_SIZE(real_co)) * sizeof(_Py_CODEUNIT);
  std::memcpy(page, real_co, copy_bytes);

  PyCodeObject *fake_co = static_cast<PyCodeObject *>(page);
  _PyInterpreterFrame *f = new _PyInterpreterFrame();
  SetFrameCode(f, fake_co);
  SetFrameInstr(f, CodeStart(fake_co) + fake_co->_co_firsttraceable);
  env.Sample(f);
  delete f;

  // Make the sampled PyCodeObject unreadable before report-time resolution
  // (without triggering CodeDeallocHook).
  if (mprotect(page, page_size, PROT_NONE) != 0) {
    munmap(page, page_size);
    Py_DECREF(real_co);
    return PyUnicode_FromString("mprotect(PROT_NONE) failed");
  }

  PyObject *traces = env.CollectTraces();
  munmap(page, page_size);
  Py_DECREF(real_co);

  std::string error_msg = expect_eq(
      1, count(traces, std::vector<TestFrame>{{"unknown", "unknown", 0}}),
      "UnreadableCodeFallback");
  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

// Installs a minimal seccomp-bpf filter that fails process_vm_readv with EPERM.
static PyObject *BlockProcessVmReadv(PyObject *self, PyObject *args) {
  (void)self;
  (void)args;
  struct sock_filter filter[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
               static_cast<uint32_t>(offsetof(struct seccomp_data, nr))),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_process_vm_readv, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  };
  struct sock_fprog prog = {
      static_cast<unsigned short>(sizeof(filter) / sizeof(filter[0])),
      filter,
  };
  if (prctl(PR_SET_NO_NEW_PRIVS, 1UL, 0UL, 0UL, 0UL) != 0) {
    return PyErr_SetFromErrno(PyExc_OSError);
  }
  if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0UL, 0UL) != 0) {
    return PyErr_SetFromErrno(PyExc_OSError);
  }
  Py_RETURN_NONE;
}

PyMethodDef Methods[] = {
    {"block_process_vm_readv", BlockProcessVmReadv, METH_NOARGS, ""},
    {"test_collect_traces", TestCollectTraces, METH_VARARGS, ""},
    {"test_collect_long_traces", TestCollectLongTraces, METH_VARARGS, ""},
    {"test_with_deallocated_code_object", TestWithDeallocatedCodeObject,
     METH_VARARGS, ""},
    {"test_unmapped_frame_pointer", TestUnmappedFramePointer, METH_VARARGS, ""},
    {"test_non_code_object", TestNonCodeObject, METH_VARARGS, ""},
    {"test_oob_instruction_pointer", TestOobInstructionPointer, METH_VARARGS,
     ""},
    {"test_cycle_detection", TestCycleDetection, METH_VARARGS, ""},
    {"test_interpreter_owned_frames", TestInterpreterOwnedFrames, METH_VARARGS,
     ""},
    {"test_invalid_cframe", TestInvalidCFrame, METH_VARARGS, ""},
    {"test_pre_start_instruction", TestPreStartInstruction, METH_VARARGS, ""},
    {"test_incomplete_frame", TestIncompleteFrame, METH_VARARGS, ""},
    {"test_unreadable_code_at_report_time", TestUnreadableCodeAtReportTime,
     METH_VARARGS, ""},
    {nullptr, nullptr, 0, nullptr} /* Sentinel */
};

struct PyModuleDef moduledef = {
    PyModuleDef_HEAD_INIT, "_profiler_test", /* name of module */
    "Unit tests for profiler",               /* module documentation */
    -1, Methods};

}  // namespace

PyMODINIT_FUNC PyInit__profiler_test(void) {
  return PyModule_Create(&moduledef);
}
