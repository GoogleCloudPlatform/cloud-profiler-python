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

import errno
import json
import os
import unittest
from unittest import mock
import googleapiclient.errors
from googlecloudprofiler import backoff
import httplib2
from google.protobuf import duration_pb2
from google.protobuf import json_format


def mock_uniform(unused_min_value, max_value):
  return max_value


class TestBackoff(unittest.TestCase):

  def setUp(self):
    self._backoff = backoff.Backoff()

  def test_server_backoff(self):
    test_duration = duration_pb2.Duration(seconds=123, nanos=560 * 1000 * 1000)
    content = {
        'error': {
            'details': [
                {
                    'retryDelay': json.loads(
                        json_format.MessageToJson(test_duration)
                    )
                }
            ],
        }
    }
    json_content = json.dumps(content)
    error = googleapiclient.errors.HttpError(
        resp=httplib2.Response({}), content=json_content.encode('utf-8')
    )
    delay = self._backoff.next_backoff(error)

    self.assertAlmostEqual(delay, 123.56)

  def test_server_backoff_malformed(self):
    content = {
        'error': {
            'details': [{'retryDelay': 'wrong-delay'}],
        }
    }
    json_content = json.dumps(content)
    error = googleapiclient.errors.HttpError(
        resp=httplib2.Response({}), content=json_content.encode('utf-8')
    )

    with mock.patch('random.uniform', mock_uniform):
      delay = self._backoff.next_backoff(error)

    self.assertAlmostEqual(delay, 60)

  def test_exponential_backoff(self):
    with mock.patch('random.uniform', mock_uniform):
      error = googleapiclient.errors.HttpError(
          resp=httplib2.Response({}), content=json.dumps({}).encode('utf-8')
      )
      for i in range(0, 16):
        delay = self._backoff.next_backoff(error)
        self.assertAlmostEqual(delay, 60 * pow(1.3, i))

      for i in range(0, 20):
        delay = self._backoff.next_backoff(error)
        self.assertAlmostEqual(delay, 3600)

  def test_exponential_backoff_without_error(self):
    with mock.patch('random.uniform', mock_uniform):
      for i in range(0, 16):
        delay = self._backoff.next_backoff()
        self.assertAlmostEqual(delay, 60 * pow(1.3, i))

      for i in range(0, 20):
        delay = self._backoff.next_backoff()
        self.assertAlmostEqual(delay, 3600)

  def test_broken_pip_exception(self):
    with mock.patch('random.uniform', mock_uniform):
      error = OSError(errno.EPIPE, os.strerror(errno.EPIPE))
      delay = self._backoff.next_backoff(error)
      self.assertAlmostEqual(delay, 10)


if __name__ == '__main__':
  unittest.main()
