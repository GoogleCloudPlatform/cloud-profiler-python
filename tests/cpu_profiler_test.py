# Copyright 2018 Google LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

import threading
import time
import unittest
import faulthandler
from googlecloudprofiler import cpu_profiler
from tests import _bench
from tests import bench


def trace_count(traces, func_name):
  """Finds the count of traces containing the given function."""
  total_count = 0
  for trace, count in traces.items():
    for frame in trace:
      if func_name == frame[0]:
        total_count += count
        continue
  return total_count


def total_trace_count(traces):
  total_count = 0
  for _, count in traces.items():
    total_count += count
  return total_count


# There is no staightforward way to know whether the child thread failed with
# an exception. The calling thread can start a child thread through this
# wrapper function. It catches any exception and store it in the given errors.
def error_trapped(func, args, errors):
  try:
    func(*args)
  except BaseException as e:  # pylint: disable=broad-except
    errors.append(e)


class TestCPUProfiler(unittest.TestCase):

  @classmethod
  def setUpClass(cls):
    super().setUpClass()
    # This has to be called before any tests. The prepare fork handlers
    # are called in the opposite order of the pthread_atfork calls. Register
    # this handler first to ensure that it's called after the profiler blocks
    # the signals.
    _bench.run_bench_at_fork(0)

  def tearDown(self):
    super().tearDown()
    _bench.run_bench_at_fork(0)

  def test_cpu_time(self):
    bench_thread = threading.Thread(target=bench.repeat_cpu_bench, args=(10,))
    bench_thread.start()
    profiler = cpu_profiler.CPUProfiler()
    traces = profiler._profile(10 * 1000 * 1000 * 1000)
    total_count = trace_count(traces, 'repeat_cpu_bench')
    bench3_count = trace_count(traces, 'cpu_bench3')
    bench7_count = trace_count(traces, 'cpu_bench7')
    while bench_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      total_count += trace_count(traces, 'repeat_cpu_bench')
      bench3_count += trace_count(traces, 'cpu_bench3')
      bench7_count += trace_count(traces, 'cpu_bench7')

    # Ideally should have 1000 samples.
    self.assertGreater(total_count, 900)
    self.assertLess(total_count, 1100)

    # Ideally repeat_cpu_bench spends 30% time on cpu_bench3.
    self.assertGreater(bench3_count / total_count, 0.2)
    self.assertLess(bench3_count / total_count, 0.4)

    # Ideally repeat_cpu_bench spends 70% time on cpu_bench7.
    self.assertGreater(bench7_count / total_count, 0.6)
    self.assertLess(bench7_count / total_count, 0.8)

  def test_cpu_time_with_regex_bench(self):
    bench_thread = threading.Thread(target=bench.repeat_regex_bench, args=(10,))
    bench_thread.start()
    profiler = cpu_profiler.CPUProfiler()
    traces = profiler._profile(10 * 1000 * 1000 * 1000)
    total_count = trace_count(traces, 'repeat_regex_bench')
    bench3_count = trace_count(traces, 'regex_bench3')
    bench7_count = trace_count(traces, 'regex_bench7')
    while bench_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      total_count += trace_count(traces, 'repeat_regex_bench')
      bench3_count += trace_count(traces, 'regex_bench3')
      bench7_count += trace_count(traces, 'regex_bench7')

    # Ideally should have 1000 samples.
    self.assertGreater(total_count, 900)
    self.assertLess(total_count, 1100)

    # Ideally repeat_regex_bench spends 30% time on regex_bench3.
    self.assertGreater(bench3_count / total_count, 0.2)
    self.assertLess(bench3_count / total_count, 0.4)

    # Ideally repeat_regex_bench spends 70% time on regex_bench7.
    self.assertGreater(bench7_count / total_count, 0.6)
    self.assertLess(bench7_count / total_count, 0.8)

  def test_multithread(self):
    cpu_bench_thread = threading.Thread(
        target=bench.repeat_cpu_bench, args=(10,))
    regex_bench_thread = threading.Thread(
        target=bench.repeat_regex_bench, args=(10,))
    profiler = cpu_profiler.CPUProfiler()
    regex_bench_thread.start()
    cpu_bench_thread.start()
    traces = profiler._profile(20 * 1000 * 1000 * 1000)
    regex_bench_count = trace_count(traces, 'repeat_regex_bench')
    regex_bench3_count = trace_count(traces, 'regex_bench3')
    regex_bench7_count = trace_count(traces, 'regex_bench7')
    cpu_bench_count = trace_count(traces, 'repeat_cpu_bench')
    cpu_bench3_count = trace_count(traces, 'cpu_bench3')
    cpu_bench7_count = trace_count(traces, 'cpu_bench7')
    while cpu_bench_thread.is_alive() or regex_bench_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      regex_bench_count += trace_count(traces, 'repeat_regex_bench')
      regex_bench3_count += trace_count(traces, 'regex_bench3')
      regex_bench7_count += trace_count(traces, 'regex_bench7')
      cpu_bench_count += trace_count(traces, 'repeat_cpu_bench')
      cpu_bench3_count += trace_count(traces, 'cpu_bench3')
      cpu_bench7_count += trace_count(traces, 'cpu_bench7')

    # Ideally should have 1000 samples.
    self.assertGreater(cpu_bench_count, 700)
    self.assertLess(cpu_bench_count, 1300)

    # Ideally repeat_cpu_bench spends 30% time on cpu_bench3.
    self.assertGreater(cpu_bench3_count / cpu_bench_count, 0.2)
    self.assertLess(cpu_bench3_count / cpu_bench_count, 0.4)

    # Ideally repeat_cpu_bench spends 70% time on cpu_bench7.
    self.assertGreater(cpu_bench7_count / cpu_bench_count, 0.6)
    self.assertLess(cpu_bench7_count / cpu_bench_count, 0.8)

    # Ideally should have 1000 samples.
    self.assertGreater(regex_bench_count, 700)
    self.assertLess(regex_bench_count, 1300)

    # Ideally repeat_regex_bench spends 30% time on regex_bench3.
    self.assertGreater(regex_bench3_count / regex_bench_count, 0.2)
    self.assertLess(regex_bench3_count / regex_bench_count, 0.4)

    # Ideally repeat_regex_bench spends 70% time on regex_bench7.
    self.assertGreater(regex_bench7_count / regex_bench_count, 0.6)
    self.assertLess(regex_bench7_count / regex_bench_count, 0.8)

  def test_with_cpp_bench(self):
    bench_thread = threading.Thread(
        target=bench.cpp_bench_caller, args=(10 * 1000,))
    bench_thread.start()
    profiler = cpu_profiler.CPUProfiler()
    traces = profiler._profile(10 * 1000 * 1000 * 1000)
    bench_count = trace_count(traces, 'cpp_bench_caller')
    while bench_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      bench_count += trace_count(traces, 'cpp_bench_caller')

    # Ideally should have 1000 samples.
    self.assertGreater(bench_count, 900)
    self.assertLess(bench_count, 1100)

  def test_with_cpp_bench_in_non_python_thread(self):
    """Native thread (e.g thread created by C++ code) has no PyThreadState."""
    bench_thread = threading.Thread(
        target=bench.cpp_bench_in_non_python_thread_caller, args=(10 * 1000,))
    bench_thread.start()
    profiler = cpu_profiler.CPUProfiler()
    traces = profiler._profile(10 * 1000 * 1000 * 1000)
    bench_count = trace_count(traces, '[Unknown - No Python thread state]')
    while bench_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      bench_count += trace_count(traces, '[Unknown - No Python thread state]')

    # Ideally should have 1000 samples.
    self.assertGreater(bench_count, 900)
    self.assertLess(bench_count, 1100)

  def test_fork_sigmask(self):
    """Tests that SIGPROF is blocked during fork and unblocked after fork."""
    loop_thread_errors = []
    loop_thread = threading.Thread(
        target=error_trapped,
        args=(bench.fork_and_cpu_bench_loop, [10, 500], loop_thread_errors))
    loop_thread.start()
    profiler = cpu_profiler.CPUProfiler()
    traces = profiler._profile(10 * 1000 * 1000 * 1000)
    bench_count = trace_count(traces, 'repeat_cpu_bench')
    fork_count = trace_count(traces, 'fork_bench')
    while loop_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      bench_count += trace_count(traces, 'repeat_cpu_bench')
      fork_count += trace_count(traces, 'fork_bench')

    # Fails the test if any exception happened on the fork thread.
    if loop_thread_errors:
      self.fail('The loop thread failed with %s' % loop_thread_errors[0])

    self.assertGreater(bench_count, 400)
    # Allows that couple of signals happen inside fork_bench before or after
    # calling fork.
    self.assertLess(fork_count, 20)

  def test_fork_sigmask_multithread(self):
    """Tests that SIGPROF is not blocked for threads not doing fork."""
    fork_thread_errors = []
    fork_thread = threading.Thread(
        target=error_trapped,
        args=(bench.fork_loop, [100, 100], fork_thread_errors))
    bench_thread_errors = []
    bench_thread = threading.Thread(
        target=error_trapped,
        args=(bench.repeat_cpu_bench, [10], bench_thread_errors))
    profiler = cpu_profiler.CPUProfiler()
    fork_thread.start()
    bench_thread.start()
    traces = profiler._profile(10 * 1000 * 1000 * 1000)
    bench_count = trace_count(traces, 'repeat_cpu_bench')
    fork_count = trace_count(traces, 'fork_bench')
    while bench_thread.is_alive() or fork_thread.is_alive():
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
      bench_count += trace_count(traces, 'repeat_cpu_bench')
      fork_count += trace_count(traces, 'fork_bench')

    # Fails the test if any exception happened on other threads.
    if fork_thread_errors:
      self.fail('The fork thread failed with %s' % fork_thread_errors[0])
    if bench_thread_errors:
      self.fail('The bench thread failed with %s' % bench_thread_errors[0])

    # Check if there are samples collected for the non-fork thread. The sample
    # count should be 1000 in ideal situation. Allow some variations as the
    # profiling thread may not be able to start immediately in the multithreaded
    # case.
    self.assertGreater(bench_count, 800)
    # Allow signals inside fork_bench before/after fork (including Python 3.12+
    # multi-threaded os.fork() DeprecationWarning overhead), while staying well
    # below the ~1000 samples expected if SIGPROF were not masked during fork.
    self.assertLess(fork_count, 150)

  def test_with_long_running_fork(self):
    """Tests that long running fork doesn't hang while profiling is on-going."""
    fork_thread_errors = []
    fork_thread = threading.Thread(
        target=error_trapped,
        args=(bench.long_running_fork, [], fork_thread_errors))
    fork_thread.start()
    profiler = cpu_profiler.CPUProfiler(period_ms=1)
    profile_thread = threading.Thread(
        target=profiler._profile, args=(10 * 1000 * 1000 * 1000,))
    profile_thread.start()

    try:
      # Checks that fork finished quickly, instead of hanging until the
      # profiler stops the signal after 10s.
      time.sleep(4)
      # Fails the test if any exception happened on the fork thread.
      if fork_thread_errors:
        self.fail('The fork thread failed with %s' % fork_thread_errors[0])
      self.assertFalse(fork_thread.is_alive())
    finally:
      profile_thread.join()
      fork_thread.join(timeout=5)


if __name__ == '__main__':
  faulthandler.enable()
  unittest.main()
