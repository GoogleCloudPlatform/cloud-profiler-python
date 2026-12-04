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

import unittest
from googlecloudprofiler import builder


class TestBuilder(unittest.TestCase):

  def test_populate_profile(self):
    traces = {
        (('func1', 'fileA', 1), ('func2', 'fileA', 2)):
            2,
        (('func3', 'fileA', 3), ('func4', 'fileC', 4), ('func5', 'fileD', 5),
         ('func6', 'fileB', 7)):
            4,
        (('func6', 'fileE', 6),):
            8,
    }
    profile_builder = builder.Builder()
    profile_builder.populate_profile(traces, 'WALL', 'nanoseconds',
                                     10 * 1000 * 1000, 10 * 1000 * 1000 * 1000)
    proto = profile_builder._profile
    period_type = proto.string_table[proto.period_type.type]
    period_unit = proto.string_table[proto.period_type.unit]
    sample_type = proto.string_table[proto.sample_type[0].type]
    sample_unit = proto.string_table[proto.sample_type[0].unit]
    profile_type = proto.string_table[proto.sample_type[1].type]
    profile_unit = proto.string_table[proto.sample_type[1].unit]
    self.assertEqual(period_type, 'WALL')
    self.assertEqual(period_unit, 'nanoseconds')
    self.assertEqual(sample_type, 'sample')
    self.assertEqual(sample_unit, 'count')
    self.assertEqual(profile_type, 'WALL')
    self.assertEqual(profile_unit, 'nanoseconds')
    self.assertEqual(proto.duration_nanos, 10 * 1000 * 1000 * 1000)

    self.assertEqual(len(proto.sample), len(traces))
    for sample in proto.sample:
      count = sample.value[0]
      value = sample.value[1]
      trace = []
      for location_id in sample.location_id:
        location = proto.location[location_id - 1]
        line = location.line[0].line
        function_id = location.line[0].function_id
        function_name = proto.string_table[proto.function[function_id - 1].name]
        filename = proto.string_table[proto.function[function_id - 1].filename]
        trace.append((function_name, filename, line))
      trace = tuple(trace)

      self.assertIn(trace, traces)
      self.assertEqual(count, traces[trace])
      self.assertEqual(value, traces[trace] * 10 * 1000 * 1000)


if __name__ == '__main__':
  unittest.main()
