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
"""A thin wrapper over C++ unit tests defined in src/_profiler_test.cc.

The C++ unit tests are compiled into the _profiler_test Python extension
module and invoked here via unittest.
"""

import unittest
from googlecloudprofiler import _profiler_test


class ProfilerTest(unittest.TestCase):
  pass


# Creates a wrapper test function for every test case defined in
# _profiler_test. The assumption is that every exported name in _profiler_test
# that starts with 'test_' is a test case, which returns a string as error
# message if the test failed. An empty string indicates the test passed.
for name in dir(_profiler_test):
  if not name.startswith('test_'):
    continue

  def _temp(self, method_name=name):
    err_msg = getattr(_profiler_test, method_name)()
    self.assertEqual('', err_msg)

  setattr(ProfilerTest, name, _temp)

if __name__ == '__main__':
  if _profiler_test is not None:
    unittest.main()
