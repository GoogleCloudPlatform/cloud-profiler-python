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

// Implements some bench functions that are used in testing.

#include <Python.h>
#include <pthread.h>
#include <sys/resource.h>

#include <cstdlib>
#include <thread>  // NOLINT

static bool fork_handler_registered;
static int fork_bench_millis;

int get_thread_cpu_millis() {
  struct rusage r;
  if (getrusage(RUSAGE_THREAD, &r) != 0) {
    abort();
  }
  return (r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1000 +
         (r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1000;
}

// A meaningless loop that runs until the CPU time consumed by the current
// thread reaches the given duration.
void BusyLoop(int duration_millis) {
  int final_millis = get_thread_cpu_millis() + duration_millis;
  while (get_thread_cpu_millis() < final_millis) {
    for (volatile int i = 0; i < (1 << 20); i++) {
    }
  }
}

static PyObject* CPPBench(PyObject* self, PyObject* args) {
  int duration_millis = 0;
  if (!PyArg_ParseTuple(args, "i", &duration_millis)) {
    return nullptr;
  }
  Py_BEGIN_ALLOW_THREADS;
  BusyLoop(duration_millis);
  Py_END_ALLOW_THREADS;
  Py_RETURN_NONE;
}

static PyObject* CPPBenchInNonPythonThread(PyObject* self, PyObject* args) {
  int duration_millis = 0;
  if (!PyArg_ParseTuple(args, "i", &duration_millis)) {
    return nullptr;
  }
  Py_BEGIN_ALLOW_THREADS;
  std::thread t(BusyLoop, duration_millis);
  t.join();
  Py_END_ALLOW_THREADS;
  Py_RETURN_NONE;
}

static void ForkBench() { BusyLoop(fork_bench_millis); }

// It's useful to make fork, with its prepare handler, runs for a given
// CPU time.
static PyObject* RunBenchAtFork(PyObject* self, PyObject* args) {
  if (!fork_handler_registered) {
    pthread_atfork(&ForkBench, nullptr, nullptr);
    fork_handler_registered = true;
  }
  if (!PyArg_ParseTuple(args, "i", &fork_bench_millis)) {
    return nullptr;
  }
  Py_RETURN_NONE;
}

static PyMethodDef BenchMethods[] = {
    {"cpp_bench", CPPBench, METH_VARARGS, "A C++ bench function."},
    {"cpp_bench_in_non_python_thread", CPPBenchInNonPythonThread, METH_VARARGS,
     "Runs bench code on a non-Python-created thread."},
    {"run_bench_at_fork", RunBenchAtFork, METH_VARARGS,
     "Adds a fork hook so that a busy bench consuming the given CPU time "
     "runs before fork."},
    {nullptr, nullptr, 0, nullptr} /* Sentinel */
};

static struct PyModuleDef moduledef = {
    PyModuleDef_HEAD_INIT, "_bench",            /* name of module */
    "Bench functions that are used in testing", /* module documentation */
    -1, BenchMethods};

PyMODINIT_FUNC PyInit__bench(void) { return PyModule_Create(&moduledef); }
