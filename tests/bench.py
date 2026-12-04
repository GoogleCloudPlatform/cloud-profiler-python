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
"""Bench functions that are used in testing."""
import os
import re
import resource
import sys
import traceback
from googlecloudprofiler import _bench


def cpu_bench():
  for _ in range(100000):
    pass
  return cpu_usage()


def cpu_bench3():
  for _ in range(2):
    cpu_bench()
  return cpu_bench()


def cpu_bench7():
  for _ in range(6):
    cpu_bench()
  return cpu_bench()


def cpu_usage():
  usage = resource.getrusage(resource.RUSAGE_THREAD)
  return usage.ru_utime + usage.ru_stime


def repeat_cpu_bench(duration_seconds):
  """Runs cpu_bench for the given amount of CPU time."""
  initial_usage = cpu_usage()
  current_usage = initial_usage
  while current_usage - initial_usage < duration_seconds:
    cpu_bench3()
    current_usage = cpu_bench7()


text = 'Python is an interpreted high-level programming language.'
for _ in range(5):
  text += text


def regex_bench():
  re.search('whatever', text)
  return cpu_usage()


def regex_bench3():
  for _ in range(2):
    regex_bench()
  return regex_bench()


def regex_bench7():
  for _ in range(6):
    regex_bench()
  return regex_bench()


def repeat_regex_bench(duration_seconds):
  """Runs regex_bench for the given amount of CPU time."""
  initial_usage = cpu_usage()
  current_usage = initial_usage
  while current_usage - initial_usage < duration_seconds:
    regex_bench3()
    current_usage = regex_bench7()


def cpp_bench_caller(duration_millis):
  _bench.cpp_bench(duration_millis)


def cpp_bench_in_non_python_thread_caller(duration_millis):
  _bench.cpp_bench_in_non_python_thread(duration_millis)


def long_running_fork():
  """Runs a long fork."""
  # Allocates large amount of memory to make fork run longer.
  strs = {}
  for i in range(100 * 1000):
    strs[i] = str(i) * 1000
  try:
    newpid = os.fork()
    if newpid == 0:
      sys.exit()
  except:
    raise RuntimeError('fork failed: %s' % traceback.format_exc())


def fork_bench():
  try:
    newpid = os.fork()
    if newpid == 0:
      sys.exit()
  except:
    raise RuntimeError('fork failed: %s' % traceback.format_exc())


def fork_and_cpu_bench_loop(count, period_millis):
  _bench.run_bench_at_fork(period_millis)
  for _ in range(count):
    fork_bench()
    repeat_cpu_bench(period_millis * 0.001)


def fork_loop(count, period_millis):
  _bench.run_bench_at_fork(period_millis)
  for _ in range(count):
    fork_bench()
