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

import timeit
import unittest
from unittest import mock
from googlecloudprofiler import pythonprofiler


# Fakes the code object as most fields are not interesting for us and some
# changed across Python versions.
class FakeCodeObject:

  def __init__(self, name, filename):
    self.co_name = name
    self.co_filename = filename


# Fakes the frame object as most fields are not interesting for us and some
# changed across Python versions.
class FakeFrameObject:

  def __init__(self, name, filename, line, previous_frame):
    self.f_code = FakeCodeObject(name, filename)
    self.f_lineno = line
    self.f_back = previous_frame


class TestBuilder(unittest.TestCase):

  def test_handler(self):
    profiler = pythonprofiler.WallProfiler(10)
    now = timeit.default_timer()
    profiler._started = True
    profiler._last_sample_time = now

    f1 = FakeFrameObject('func1', 'file1', 2, None)
    f2 = FakeFrameObject('func2', 'file2', 4, f1)
    f3 = FakeFrameObject('func3', 'file3', 6, f2)
    f4 = FakeFrameObject('func4', 'file4', 8, f3)
    f5 = FakeFrameObject('func5', 'file5', 10, f3)

    self._mock_now = now
    with mock.patch('timeit.default_timer', self._mock_timer):
      self._mock_now += 0.01
      profiler._handler(14, f4)
      expected_traces = {
          (('func4', 'file4', 8), ('func3', 'file3', 6), ('func2', 'file2', 4),
           ('func1', 'file1', 2)):
              1
      }

      self.assertEqual(profiler._traces, expected_traces)

      self._mock_now += 0.01
      profiler._handler(14, f4)
      expected_traces = {
          (('func4', 'file4', 8), ('func3', 'file3', 6), ('func2', 'file2', 4),
           ('func1', 'file1', 2)):
              2
      }

      self.assertEqual(profiler._traces, expected_traces)

      self._mock_now += 0.01
      profiler._handler(14, f3)
      expected_traces = {
          (('func4', 'file4', 8), ('func3', 'file3', 6), ('func2', 'file2', 4),
           ('func1', 'file1', 2)):
              2,
          (('func3', 'file3', 6), ('func2', 'file2', 4), ('func1', 'file1', 2)):
              1
      }

      self.assertEqual(profiler._traces, expected_traces)

      self._mock_now += 0.01
      profiler._handler(14, f5)
      expected_traces = {
          (('func4', 'file4', 8), ('func3', 'file3', 6), ('func2', 'file2', 4),
           ('func1', 'file1', 2)):
              2,
          (('func5', 'file5', 10), ('func3', 'file3', 6), ('func2', 'file2', 4),
           ('func1', 'file1', 2)):
              1,
          (('func3', 'file3', 6), ('func2', 'file2', 4), ('func1', 'file1', 2)):
              1
      }

      self.assertEqual(profiler._traces, expected_traces)

  def test_handler_missed_signal(self):
    profiler = pythonprofiler.WallProfiler(10)
    now = timeit.default_timer()
    profiler._started = True
    profiler._last_sample_time = now

    f1 = FakeFrameObject('func1', 'file1', 2, None)
    f2 = FakeFrameObject('func2', 'file2', 4, f1)
    f3 = FakeFrameObject('func3', 'file3', 6, f1)

    self._mock_now = now
    with mock.patch('timeit.default_timer', self._mock_timer):
      self._mock_now += 0.01
      profiler._handler(14, f2)
      expected_traces = {(('func2', 'file2', 4), ('func1', 'file1', 2)): 1}

      self.assertEqual(profiler._traces, expected_traces)

      self._mock_now += 0.051
      profiler._handler(14, f3)
      expected_traces = {
          (('func2', 'file2', 4), ('func1', 'file1', 2)): 1,
          (('func3', 'file3', 6), ('func1', 'file1', 2)): 5
      }

      self.assertEqual(profiler._traces, expected_traces)

      self._mock_now += 0.025
      profiler._handler(14, f3)
      expected_traces = {
          (('func2', 'file2', 4), ('func1', 'file1', 2)): 1,
          (('func3', 'file3', 6), ('func1', 'file1', 2)): 7
      }

      self.assertEqual(profiler._traces, expected_traces)

      self._mock_now += 0.005
      profiler._handler(14, f3)
      expected_traces = {
          (('func2', 'file2', 4), ('func1', 'file1', 2)): 1,
          (('func3', 'file3', 6), ('func1', 'file1', 2)): 8
      }

      self.assertEqual(profiler._traces, expected_traces)

  def _mock_timer(self):
    return self._mock_now


if __name__ == '__main__':
  unittest.main()
