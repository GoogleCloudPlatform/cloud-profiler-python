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

#include <string>

#include "clock.h"
#include "profiler.h"

// 0x030B0000 is 3.11.
#define PY_311 0x030B0000
#if PY_VERSION_HEX >= PY_311

#define Py_BUILD_CORE
#include "internal/pycore_frame.h"
#undef Py_BUILD_CORE

using PyFrameImpl = _PyInterpreterFrame;

#else

using PyFrameImpl = PyFrameObject;

#endif  // PY_VERSION_HEX >= PY_311

namespace {
PyThreadState *fake_thread_state = nullptr;
PyThreadState *FakeGetThreadState() { return fake_thread_state; }

struct TestFrame {
  std::string name;
  std::string filename;
  int lineno;
};

#if PY_VERSION_HEX >= PY_311

_PyInterpreterFrame *buildCallStack(std::vector<TestFrame> *frames) {
  _PyInterpreterFrame dummy;
  _PyInterpreterFrame *prev = &dummy;
  for (const auto &frame : *frames) {
    PyCodeObject *co = PyCode_NewEmpty(frame.filename.c_str(),
                                       frame.name.c_str(), frame.lineno);
    _PyInterpreterFrame *f = new _PyInterpreterFrame();
    f->f_code = co;
    // Make the frame complete. Copied from
    // https://github.com/python/cpython/blob/v3.11.4/Objects/frameobject.c#L1068-L1069
    f->prev_instr = _PyCode_CODE(co) + co->_co_firsttraceable;

    prev->previous = f;
    prev = f;
  }

  _PyInterpreterFrame *head = dummy.previous;
  return head;
}

void clearCallStack(_PyInterpreterFrame *frame) {
  while (frame != nullptr) {
    _PyInterpreterFrame *back = frame->previous;
    Py_DECREF(frame->f_code);
    delete frame;
    frame = back;
  }
}

void setPyFrame(PyThreadState *ts, _PyInterpreterFrame *frame) {
  ts->cframe->current_frame = frame;
}

#else

PyFrameObject *buildCallStack(std::vector<TestFrame> *frames) {
  PyFrameObject dummy;
  PyFrameObject *prev = &dummy;
  for (const auto &frame : *frames) {
    PyCodeObject *co = PyCode_NewEmpty(frame.filename.c_str(),
                                       frame.name.c_str(), frame.lineno);
    PyFrameObject *f = new PyFrameObject();
    f->f_code = co;
    f->f_lineno = frame.lineno;
    prev->f_back = f;
    prev = f;
  }

  PyFrameObject *head = dummy.f_back;
  return head;
}

void clearCallStack(PyFrameObject *frame) {
  while (frame != nullptr) {
    PyFrameObject *back = frame->f_back;
    Py_DECREF(frame->f_code);
    delete frame;
    frame = back;
  }
}

void setPyFrame(PyThreadState *ts, PyFrameObject *frame) { ts->frame = frame; }
#endif  // PY_VERSION_HEX >= PY_311

int count(PyObject *traces, std::vector<TestFrame> trace) {
  PyObject *key, *value;
  Py_ssize_t pos = 0;
  uint64_t count = 0;
  while (PyDict_Next(traces, &pos, &key, &value)) {
    Py_ssize_t len = PyTuple_GET_SIZE(key);
    if (len != trace.size()) {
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

static PyObject *TestCollectTraces(PyObject *self, PyObject *args) {
  CPUProfiler p(10 * kNanosPerSecond, 10 * kNanosPerMilli);
  get_thread_state_func = FakeGetThreadState;
  CodeDeallocHook dealloc_hook;

  fake_thread_state = nullptr;
  p.Handle(SIGPROF, 0, 0);

  PyThreadState test_thread_state;
  test_thread_state.cframe = &test_thread_state.root_cframe;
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
  test_thread_state.cframe = &test_thread_state.root_cframe;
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
  test_thread_state.cframe = &test_thread_state.root_cframe;
  fake_thread_state = &test_thread_state;

  std::vector<TestFrame> f;
  for (int i = 0; i < 100; i++) {
    f.push_back({"func" + std::to_string(i), "file" + std::to_string(i), i});
  }
  PyFrameImpl *frame = buildCallStack(&f);
  setPyFrame(fake_thread_state, frame);
  p.Handle(SIGPROF, 0, 0);
  p.Handle(SIGPROF, 0, 0);

  clearCallStack(frame);

  p.Flush();
  PyObject *traces = p.PythonTraces();

  std::string error_msg = expect_eq(2, count(traces, f), "Trace");

  Py_DECREF(traces);
  return PyUnicode_FromString(error_msg.c_str());
}

PyMethodDef Methods[] = {
    {"test_collect_traces", TestCollectTraces, METH_VARARGS, ""},
    {"test_collect_long_traces", TestCollectLongTraces, METH_VARARGS, ""},
    {"test_with_deallocated_code_object", TestWithDeallocatedCodeObject,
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
